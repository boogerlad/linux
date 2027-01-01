// SPDX-License-Identifier: GPL-2.0-only

//! The power services of the T8152's GPU.
//!
//! This GPU has no power domain. Three services of the SoC's power controller feed it, one for SGX
//! and one for each coprocessor, and this driver owns them. `drivers/pmdomain/apple/pmgr-psd.c` has
//! the same registers for the services that are power domains.

use kernel::bindings;
use kernel::error::Result;
use kernel::ffi::c_ulong;
use kernel::prelude::*;

use super::IoRegion;

/// The state the service is in. Reading it clears the acknowledgment.
pub(super) const STATE: usize = 0x80;
const STATE_MASK: u32 = 0x7;
/// The state it is asked for.
pub(super) const REQUEST: usize = 0x90;
/// Whether it has carried out the last request.
const ACK: usize = 0xbc;
const ACK_DONE: u32 = 1 << 0;
const REGS_SIZE: usize = 0xc0;

/// The state without power, of every service.
#[cfg(CONFIG_APPLE_SOC_SLEEP)]
const OFF: u32 = 6;

/// How long only the acknowledgment counts, and not the state alone.
const ACK_ONLY_US: u32 = 5_000;
const TIMEOUT_US: u32 = 1_000_000;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Service {
    Gfx,
    Gfx1,
    Sgx,
}

impl Service {
    /// In the order they go off. The coprocessors have the same places in `sleep::STOP_ORDER`.
    #[cfg(CONFIG_APPLE_SOC_SLEEP)]
    pub(crate) const OFF_ORDER: [Self; 3] = [Self::Gfx, Self::Gfx1, Self::Sgx];

    /// The name of its registers in the GPU's node.
    const fn reg_name(self) -> &'static CStr {
        match self {
            Self::Gfx => c"psd-gfx-asc",
            Self::Gfx1 => c"psd-gfx1-asc",
            Self::Sgx => c"psd-sgx",
        }
    }

    /// The state it is on in. The mailbox driver touches a coprocessor in this state only.
    const fn on(self) -> u32 {
        match self {
            Self::Gfx | Self::Gfx1 => 2,
            Self::Sgx => 0,
        }
    }
}

/// Asks a service for the state `target` and waits until it is in it. `pause` waits between two
/// looks at it and returns for how many microseconds.
fn request(
    target: u32,
    mut read: impl FnMut(usize) -> u32,
    mut write: impl FnMut(usize, u32),
    mut pause: impl FnMut() -> u32,
) -> Result {
    if read(STATE) & STATE_MASK == target {
        return Ok(());
    }
    write(REQUEST, target);

    let mut waited = 0;
    loop {
        // The mailbox driver reads the state, too, and may have cleared the acknowledgment.
        if (read(ACK) & ACK_DONE != 0 || waited >= ACK_ONLY_US)
            && read(STATE) & STATE_MASK == target
        {
            return Ok(());
        }
        if waited >= TIMEOUT_US {
            return Err(ETIMEDOUT);
        }
        waited += pause();
    }
}

/// Maps the registers of a power service of the GPU `dev`.
pub(crate) fn map(dev: *mut bindings::device, service: Service) -> Result<IoRegion> {
    if dev.is_null() {
        return Err(EINVAL);
    }
    // SAFETY: `dev` is the GPU's, which is embedded in a platform device.
    let pdev = unsafe { kernel::container_of!(dev, bindings::platform_device, dev) };
    IoRegion::ioremap(pdev, -1, Some(service.reg_name()))
        .filter(|regs| regs.size >= REGS_SIZE as u64)
        .ok_or(ENODEV)
}

fn readl(regs: &IoRegion, reg: usize) -> u32 {
    // SAFETY: `reg` is an aligned register below `REGS_SIZE`, and `map()` checked the size.
    unsafe { bindings::readl(regs.base.add(reg).cast()) }
}

fn writel(regs: &IoRegion, reg: usize, val: u32) {
    // SAFETY: as in `readl()`.
    unsafe { bindings::writel(val, regs.base.add(reg).cast()) };
}

/// Turns a power service of the GPU on. May sleep.
pub(crate) fn power_on(dev: *mut bindings::device, service: Service) -> Result {
    const PAUSE_US: u32 = 1000;
    let regs = map(dev, service)?;

    request(
        service.on(),
        |reg| readl(&regs, reg),
        |reg, val| writel(&regs, reg, val),
        || {
            // SAFETY: the callers may sleep.
            unsafe { bindings::usleep_range(PAUSE_US as c_ulong, 1200) };
            PAUSE_US
        },
    )
    .inspect_err(|_| {
        // SAFETY: `dev` is the live device of the GPU.
        let dev: &kernel::device::Device = unsafe { kernel::device::Device::from_raw(dev) };
        dev_err!(
            dev,
            "Aurora GPU: PSD {:?} -> {} timed out\n",
            service,
            service.on()
        );
    })
}

/// The state of the service whose registers [`map`] mapped.
#[cfg(CONFIG_APPLE_SOC_SLEEP)]
pub(crate) fn state(regs: &IoRegion) -> u32 {
    readl(regs, STATE) & STATE_MASK
}

/// Whether the service is on, so that the registers of what it feeds answer.
#[cfg(CONFIG_APPLE_SOC_SLEEP)]
pub(crate) fn is_on(regs: &IoRegion, service: Service) -> bool {
    state(regs) == service.on()
}

/// Turns a power service of the GPU off at the commit of a deep sleep. Busy-waits.
#[cfg(CONFIG_APPLE_SOC_SLEEP)]
pub(crate) fn power_off_atomic(regs: &IoRegion) -> Result {
    const PAUSE_US: u32 = 10;

    request(
        OFF,
        |reg| readl(regs, reg),
        |reg, val| writel(regs, reg, val),
        || {
            // SAFETY: a short busy-wait, which every context allows.
            unsafe { bindings::udelay(PAUSE_US as c_ulong) };
            PAUSE_US
        },
    )
}

#[kernel::macros::kunit_tests(aurora_psd)]
mod tests {
    use super::*;
    use core::cell::Cell;

    const PAUSE_US: u32 = 10;

    /// A service that is off and carries out a request `delay_us` after it.
    struct Fake {
        delay_us: u32,
        /// Whether its acknowledgment is there to be seen.
        acks: bool,
        state: Cell<u32>,
        ack: Cell<bool>,
        asked_for: Cell<Option<u32>>,
        requests: Cell<u32>,
        waited: Cell<u32>,
    }

    impl Fake {
        fn new(delay_us: u32, acks: bool) -> Self {
            Self {
                delay_us,
                acks,
                state: Cell::new(6),
                ack: Cell::new(false),
                asked_for: Cell::new(None),
                requests: Cell::new(0),
                waited: Cell::new(0),
            }
        }

        fn request(&self, target: u32) -> Result {
            request(
                target,
                |reg| match reg {
                    STATE => {
                        self.ack.set(false);
                        // The other bits are not the state.
                        0xfff8 | self.state.get()
                    }
                    ACK => 0xfffe | u32::from(self.ack.get()),
                    _ => u32::MAX,
                },
                |reg, val| {
                    assert_eq!(reg, REQUEST);
                    self.asked_for.set(Some(val));
                    self.requests.set(self.requests.get() + 1);
                },
                || {
                    self.waited.set(self.waited.get() + PAUSE_US);
                    if self.waited.get() == self.delay_us {
                        self.state.set(self.asked_for.get().unwrap_or(7));
                        self.ack.set(self.acks);
                    }
                    PAUSE_US
                },
            )
        }
    }

    #[test]
    fn aurora_psd_ack_test() {
        let io = Fake::new(30, true);
        assert_eq!(io.request(2), Ok(()));
        // Seen at once: the state was not read before the acknowledgment.
        assert_eq!((io.waited.get(), io.requests.get()), (30, 1));
        // It is in that state already: nothing is asked for.
        assert_eq!(io.request(2), Ok(()));
        assert_eq!((io.waited.get(), io.requests.get()), (30, 1));
    }

    #[test]
    fn aurora_psd_ack_cleared_test() {
        let io = Fake::new(30, false);
        assert_eq!(io.request(0), Ok(()));
        assert_eq!((io.waited.get(), io.requests.get()), (ACK_ONLY_US, 1));
    }

    #[test]
    fn aurora_psd_timeout_test() {
        let io = Fake::new(u32::MAX, true);
        assert_eq!(io.request(0), Err(ETIMEDOUT));
        assert_eq!((io.waited.get(), io.requests.get()), (TIMEOUT_US, 1));
    }

    #[test]
    fn aurora_psd_services_test() {
        for (service, name, on) in [
            (Service::Gfx, c"psd-gfx-asc", 2),
            (Service::Gfx1, c"psd-gfx1-asc", 2),
            (Service::Sgx, c"psd-sgx", 0),
        ] {
            assert_eq!(service.reg_name(), name);
            assert_eq!(service.on(), on);
        }
        // SGX comes on first and goes off last.
        #[cfg(CONFIG_APPLE_SOC_SLEEP)]
        assert_eq!(
            Service::OFF_ORDER,
            [Service::Gfx, Service::Gfx1, Service::Sgx]
        );
    }
}
