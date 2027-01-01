#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the T8152's display stop at a deep sleep's commit against a model of its firmware.

The firmware of the T8152's display processors starts again only after its power was off,
which nothing but a sleep does. So it may not be stopped before the sleep driver's last
refusal, and then it has to stop in one order:

- The AP link is released first. Without that the firmware answers no idle, and after it,
  it can't call Linux any more. Nothing is sent over a call that is still open.
- An idled CPU stops by itself. One that did not idle runs, and can send, until its run bit
  is off. So the mailbox is read for the last time after that: a message left unread keeps
  the SoC from powering down.

KUnit covers the suspend and the resume around it (dcp_s2r_test.c). The stop and its
registration are not in reach there: they need the mailbox, and a kernel at EL2.

--mutation names a defect in the driver that the test has to find.
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DCP = "drivers/gpu/drm/apple/dcp.c"

RUN_OFF = "\twritel(readl(control) & ~APPLE_DCP_COPROC_CPU_CONTROL_RUN, control);\n" * 2
LAST_READ = "\tapple_rtkit_mailbox_recv_off(dcp->rtk);\n"
# The T8152's stop, told from the other uses of the same calls by what follows it
TAIL = "\tWRITE_ONCE(dcp->s2r_fw_down, true);\n\n\treturn ret;\n"

MUTATIONS = {
    # Idle it with the AP link still held: it does not answer.
    "no-release": (
        "\tret = iomfb_s2r_500_polled_v27(dcp);\n",
        "\tret = 0;\n",
    ),
    # Idle it although it did not take the release.
    "idle-unreleased": (
        "\tif (!ret)\n\t\tret = apple_rtkit_sleep_idle_polled(dcp->rtk, control, &us);\n",
        "\tret = apple_rtkit_sleep_idle_polled(dcp->rtk, control, &us);\n",
    ),
    # Send the release with the mailbox still in the interrupt's hands.
    "release-unpolled": (
        "\tapple_rtkit_polled_begin(dcp->rtk);\n",
        "",
    ),
    "keep-run": (RUN_OFF + LAST_READ + TAIL, LAST_READ + TAIL),
    "read-before-stop": (RUN_OFF + LAST_READ + TAIL, LAST_READ + RUN_OFF + TAIL),
    "last-message-unread": (RUN_OFF + LAST_READ + TAIL, RUN_OFF + TAIL),
    "not-marked-down": (LAST_READ + TAIL, LAST_READ + "\n\treturn ret;\n"),
    "failure-unreported": (LAST_READ + TAIL, LAST_READ + TAIL.replace("ret;", "0;")),
    "check-misses-crash": (
        "\treturn READ_ONCE(dcp->crashed) || !iomfb_channels_idle(dcp) ? -EBUSY : 0;\n",
        "\treturn !iomfb_channels_idle(dcp) ? -EBUSY : 0;\n",
    ),
    "check-misses-call": (
        "\treturn READ_ONCE(dcp->crashed) || !iomfb_channels_idle(dcp) ? -EBUSY : 0;\n",
        "\treturn READ_ONCE(dcp->crashed) ? -EBUSY : 0;\n",
    ),
    "no-last-check": (
        "\tret = apple_sleep_coproc_set_last_check(dcp->dev, dcp_t8152_commit_check);\n",
        "\tret = 0;\n",
    ),
    # The next sleep finds the failed registration and can't register again.
    "keep-failed-registration": (
        "\tif (ret) {\n\t\tapple_sleep_coproc_unregister(dcp->dev);\n\t\treturn ret;\n\t}\n",
        "\tif (ret)\n\t\treturn ret;\n",
    ),
    "after-the-gpu": ("\tapple_sleep_coproc_set_early(dcp->dev);\n", ""),
    "never-ready": (
        "\tapple_sleep_coproc_set_early(dcp->dev);\n"
        "\tapple_sleep_coproc_set_ready(dcp->dev, true);\n",
        "\tapple_sleep_coproc_set_early(dcp->dev);\n",
    ),
    "refused-as-stopped": (
        "\tstopped = apple_sleep_coproc_stopped(dcp->dev);\n",
        "\tstopped = true;\n",
    ),
    "keep-registration": (
        "\tstopped = apple_sleep_coproc_stopped(dcp->dev);\n"
        "\tapple_sleep_coproc_unregister(dcp->dev);\n",
        "\tstopped = apple_sleep_coproc_stopped(dcp->dev);\n",
    ),
}

HARNESS = r"""
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef uint32_t u32;
#define __iomem
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define KUNIT_STATIC_STUB_REDIRECT(...) do { } while (0)

#define APPLE_DCP_COPROC_CPU_CONTROL 0
#define APPLE_DCP_COPROC_CPU_CONTROL_RUN (1u << 4)

struct device { int id; };
struct apple_rtkit { int id; };
struct apple_dcp {
	struct device *dev;
	struct apple_rtkit *rtk;
	uint8_t *coproc_reg;
	bool crashed;
	bool s2r_fw_down;
	bool commit_stop_armed;
	bool call_open;
};

/* The firmware, its CPU, and the mailbox it sends through */
static struct {
	u32 control;
	bool hangs;		/* takes no command any more */
	bool released;		/* the AP link: no calls to Linux from here on */
	bool idle;		/* back only after a loss of power */
	int unread;
	bool polled;		/* the mailbox is read by the stop, not by its interrupt */
	int idles_tried;
} fw;

static void fw_start(void)
{
	memset(&fw, 0, sizeof(fw));
	fw.control = APPLE_DCP_COPROC_CPU_CONTROL_RUN | 1;
}

static u32 readl(void *addr)
{
	assert(addr == &fw.control);
	return fw.control;
}

/* A CPU that has not idled can send up to the last moment. */
static void writel(u32 val, void *addr)
{
	assert(addr == &fw.control);
	assert((val | APPLE_DCP_COPROC_CPU_CONTROL_RUN) ==
	       (fw.control | APPLE_DCP_COPROC_CPU_CONTROL_RUN));
	if ((fw.control & ~val & APPLE_DCP_COPROC_CPU_CONTROL_RUN) && !fw.idle)
		fw.unread++;
	fw.control = val;
}

static bool iomfb_channels_idle(struct apple_dcp *dcp) { return !dcp->call_open; }

static void apple_rtkit_polled_begin(struct apple_rtkit *rtk)
{
	(void)rtk;
	assert(!fw.polled);
	fw.polled = true;
}

static void apple_rtkit_polled_end(struct apple_rtkit *rtk)
{
	(void)rtk;
	assert(fw.polled);
	fw.polled = false;
}

static int iomfb_s2r_500_polled_v27(struct apple_dcp *dcp)
{
	assert(fw.polled && fw.control & APPLE_DCP_COPROC_CPU_CONTROL_RUN);
	if (!iomfb_channels_idle(dcp))
		return -EBUSY;
	if (fw.hangs)
		return -ETIMEDOUT;
	fw.released = true;
	return 0;
}

/* As on a mailbox without a receive enable: if it fails, the CPU's run bit is off as well. */
static int apple_rtkit_sleep_idle_polled(struct apple_rtkit *rtk, void *control, unsigned int *us)
{
	(void)rtk;
	*us = 0;
	assert(!fw.polled && control == &fw.control);
	assert(fw.control & APPLE_DCP_COPROC_CPU_CONTROL_RUN);
	fw.idles_tried++;
	if (!fw.released || fw.hangs) {
		writel(readl(control) & ~APPLE_DCP_COPROC_CPU_CONTROL_RUN, control);
		return -ETIMEDOUT;
	}
	fw.idle = true;
	return 0;
}

static void apple_rtkit_mailbox_recv_off(struct apple_rtkit *rtk)
{
	(void)rtk;
	assert(!fw.polled);
	fw.unread = 0;
}

/* The sleep driver */
static struct {
	struct device *dev;
	int (*stop)(void *data);
	int (*check)(void *data);
	void *data;
	bool ready, stopped, early;
	int stop_ret, register_ret, check_ret;
} engine;

static int apple_sleep_coproc_register_first(struct device *dev, int (*stop)(void *), void *data)
{
	if (engine.register_ret)
		return engine.register_ret;
	if (engine.dev)
		return -EEXIST;
	engine.dev = dev;
	engine.stop = stop;
	engine.data = data;
	return 0;
}

static int __attribute__((unused)) apple_sleep_coproc_set_last_check(struct device *dev,
								     int (*check)(void *))
{
	assert(engine.dev == dev && !engine.ready);
	if (engine.check_ret)
		return engine.check_ret;
	engine.check = check;
	return 0;
}

static void __attribute__((unused)) apple_sleep_coproc_set_early(struct device *dev)
{
	assert(engine.dev == dev && !engine.ready);
	engine.early = true;
}

static void __attribute__((unused)) apple_sleep_coproc_set_ready(struct device *dev, bool ready)
{
	assert(engine.dev == dev);
	engine.ready = ready;
}

static bool __attribute__((unused)) apple_sleep_coproc_stopped(struct device *dev)
{
	return engine.dev == dev && engine.stopped;
}

static void __attribute__((unused)) apple_sleep_coproc_unregister(struct device *dev)
{
	if (engine.dev == dev)
		memset(&engine, 0, sizeof(engine));
}

/*
 * The commit: refused by the last check, or the stop, and then the SoC has to power down. A
 * failed stop can't hold it up any more.
 */
static int commit(void)
{
	assert(engine.dev && engine.ready && engine.early);
	if (engine.check && engine.check(engine.data))
		return -EBUSY;
	engine.stop_ret = engine.stop(engine.data);
	engine.stopped = true;
	assert(!(fw.control & APPLE_DCP_COPROC_CPU_CONTROL_RUN));
	assert(!fw.unread && !fw.polled);
	return 0;
}
"""

TESTS = r"""
static struct device dev;
static struct apple_rtkit rtk;

static struct apple_dcp start(void)
{
	memset(&engine, 0, sizeof(engine));
	fw_start();
	return (struct apple_dcp) {
		.dev = &dev, .rtk = &rtk, .coproc_reg = (uint8_t *)&fw.control,
	};
}

/* What the suspend does with it */
static int hand_over(struct apple_dcp *dcp)
{
	int ret = dcp_t8152_commit_register(dcp);

	dcp->commit_stop_armed = !ret;
	return ret;
}

int main(void)
{
	struct apple_dcp dcp = start();
	int i;

	/* Two sleeps refused before the commit: the firmware knows nothing of them. */
	for (i = 0; i < 2; i++) {
		assert(!hand_over(&dcp));
		assert(!dcp_commit_stop_disarm(&dcp));
		assert(!dcp.commit_stop_armed && !dcp.s2r_fw_down && !engine.dev);
		assert(!fw.released && !fw.idles_tried);
		assert(fw.control & APPLE_DCP_COPROC_CPU_CONTROL_RUN);
	}
	/* Nothing handed over: nothing stopped. */
	assert(!dcp_commit_stop_disarm(&dcp));

	/* One that happens: released, idled, and its CPU off. */
	assert(!hand_over(&dcp) && !commit() && !engine.stop_ret);
	assert(fw.released && fw.idle && fw.control == 1 && dcp.s2r_fw_down);
	assert(dcp_commit_stop_disarm(&dcp) && !engine.dev);

	/* The last moment to refuse: crashed since, or a call nobody will answer any more */
	for (i = 0; i < 2; i++) {
		dcp = start();
		assert(!hand_over(&dcp));
		dcp.crashed = !i;
		dcp.call_open = i;
		assert(commit() == -EBUSY);
		assert(!fw.released && !fw.idles_tried && !dcp.s2r_fw_down);
		assert(!dcp_commit_stop_disarm(&dcp));
	}

	/* A call that came after that, or a firmware that hangs: no idle, but its CPU stops. */
	for (i = 0; i < 2; i++) {
		dcp = start();
		assert(!hand_over(&dcp));
		engine.check = NULL;
		dcp.call_open = !i;
		fw.hangs = i;
		assert(!commit() && engine.stop_ret == (i ? -ETIMEDOUT : -EBUSY));
		assert(!fw.released && !fw.idles_tried && dcp.s2r_fw_down);
		assert(dcp_commit_stop_disarm(&dcp));
	}

	/* No room for the stop, or for its check: nothing is left behind for the next sleep. */
	dcp = start();
	engine.register_ret = -ENOSPC;
	assert(hand_over(&dcp) == -ENOSPC && !engine.dev);
	engine.register_ret = 0;
	engine.check_ret = -ENOENT;
	assert(hand_over(&dcp) == -ENOENT && !engine.dev);
	assert(!hand_over(&dcp) && !commit() && !engine.stop_ret);

	return 0;
}
"""


def block(text, start):
    depth = 0
    for end in range(text.index("{", start), len(text)):
        depth += text[end] == "{"
        depth -= text[end] == "}"
        if not depth:
            return text[start:end + 1]
    raise AssertionError("unbalanced function")


def function(text, name):
    match = re.search(r"\n(static [^\n;]*\b" + name + r"\([^;{}]*\)\n)\{", text)
    assert match, name
    return block(text, match.start(1))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--mutation", choices=sorted(MUTATIONS))
    args = parser.parse_args()

    source = (ROOT / DCP).read_text()
    code = "\n\n".join(function(source, name) for name in (
        "dcp_commit_stop_disarm",
        "dcp_t8152_commit_stop",
        "dcp_t8152_commit_check",
        "dcp_t8152_commit_register",
    ))
    if args.mutation:
        old, new = MUTATIONS[args.mutation]
        assert code.count(old) == 1, f"mutation {args.mutation!r} did not match once"
        code = code.replace(old, new)

    with tempfile.TemporaryDirectory() as directory:
        c_path = Path(directory) / "t8152_commit_stop.c"
        exe_path = c_path.with_suffix("")
        c_path.write_text("\n".join([HARNESS, code, TESTS]))
        subprocess.run(
            ["clang", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
             *(["-Wno-unused-function", "-Wno-unused-variable"] if args.mutation else []),
             "-fsanitize=address,undefined", str(c_path), "-o", str(exe_path)],
            check=True,
        )
        if subprocess.run([str(exe_path)]).returncode:
            sys.exit(1)

    print("PASS dcp_t8152_commit_stop: handed over in the suspend, stopped only at the commit: "
          "link released, idled, run bit off, mailbox read last; refused sleeps leave it running")


if __name__ == "__main__":
    main()
