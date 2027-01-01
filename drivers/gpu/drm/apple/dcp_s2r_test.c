// SPDX-License-Identifier: GPL-2.0-only
/* Included by dcp.c to verify DART wake ordering on s2r_disp_dart_with_dcp pipelines. */
#include <kunit/device.h>
#include <kunit/of.h>
#include <kunit/static_stub.h>
#include <kunit/test.h>
#include <linux/gpio/driver.h>
#include <linux/gpio/machine.h>

#include "dcp-fabric-internal.h"

enum dcp_s2r_test_op {
	DCP_S2R_TEST_GAPF = 1,
	DCP_S2R_TEST_EXT_DOMAINS_ON,
	DCP_S2R_TEST_DOMAINS_OFF,
	DCP_S2R_TEST_DOMAINS_ON,
	DCP_S2R_TEST_POWER_DARK_OFF,
	DCP_S2R_TEST_DCP_STREAMS_ON,
	DCP_S2R_TEST_DISP_STREAMS_ON,
	DCP_S2R_TEST_EXT_RTKIT_CYCLED,
	DCP_S2R_TEST_EXT_RTKIT_SLEEP,
	DCP_S2R_TEST_WARM_RTKIT_BOOT,
	DCP_S2R_TEST_T8103_13_5_RTKIT_WAKE,
	DCP_S2R_TEST_EXT_WITHDRAW_DPTX,
	DCP_S2R_TEST_13_5_A500,
	DCP_S2R_TEST_13_5_IDLE,
	DCP_S2R_TEST_MAILBOX_OFF,
	DCP_S2R_TEST_DISP_STREAMS_OFF,
	DCP_S2R_TEST_DCP_STREAMS_OFF,
	DCP_S2R_TEST_RETAIN_SESSION,
	DCP_S2R_TEST_RELEASE_PIODMA,
};

/* The lines of an HDMI port: its HPD, its +5 V, and the supply of the converter behind it */
enum dcp_s2r_test_hdmi_line {
	DCP_S2R_TEST_HDMI_HPD,
	DCP_S2R_TEST_HDMI_5V,
	DCP_S2R_TEST_HDMI_CONVERTER,
	DCP_S2R_TEST_HDMI_LINES,
};

struct dcp_s2r_test_ctx {
	struct apple_dcp *dcp;
	struct device dev;
	struct device dcp_dart;
	struct device disp_dart;
	struct device_node node;
	enum dcp_s2r_test_op ops[16];
	u32 coproc_regs[0x50 / sizeof(u32)];
	u32 dcp_streams;
	u32 disp_streams;
	unsigned int nops;
	unsigned int idle_calls;
	unsigned int undo_calls;
	unsigned int put_darts_calls;
	unsigned int a500_calls;
	int idle_ret;
	int streams_ret;
	int power_ret;
	int rtkit_wake_ret;
	int domains_off_ret;
	int domains_on_ret;
	unsigned int mailbox_off_calls;
	unsigned int retain_session_calls;
	unsigned int release_piodma_calls;
	unsigned int power_calls;
	bool power_d572;
	bool power_leaves_call;
	bool rtkit_crashed;
	bool domains_on_saw_up;
	bool find_darts_missing_dcp;
	bool withdraw_saw_hpd_done;
	bool withdraw_saw_crtc_off;
	struct property compatible;
	struct gpio_chip hdmi_gc;
	int hdmi_lines[DCP_S2R_TEST_HDMI_LINES];
	ktime_t hdmi_converter_down;
	s64 hdmi_converter_off_us;
	unsigned int hdmi_setups;
	unsigned int hdmi_connects;
	unsigned int hdmi_cold_connects;
	struct device *dark_fails;
	int register_ret;
	int disconnect_ret;
	bool dcp_dark;
	bool disp_dark;
	bool quiesced;
	bool registered;
	bool slept;
	/* T8152: DRM's side of the display, its link work, and the USB-C port it may be on */
	struct kunit *test;
	struct apple_connector con;
	struct apple_connector idle_con;
	unsigned int hotplugs;
	unsigned int links;
	struct completion link_go;
	struct delayed_work link_release;
	bool plug_at_connect;
	bool connect_blocks;
	struct completion connecting;
	struct completion connect_go;
	struct apple_dcp_typec_port port;
	struct apple_dcp_typec_route route;
	unsigned int typec_connects;
	unsigned int port_asked;
	bool port_changed;
	unsigned int powerons;
	unsigned int poweroffs;
};

static struct dcp_s2r_test_ctx *dcp_s2r_test_current(struct kunit **out_test)
{
	struct kunit *test = kunit_get_current_test();

	if (out_test)
		*out_test = test;
	return test ? test->priv : NULL;
}

static void dcp_s2r_test_push(struct dcp_s2r_test_ctx *ctx, enum dcp_s2r_test_op op)
{
	struct kunit *test = kunit_get_current_test();

	KUNIT_ASSERT_LT(test, ctx->nops, (unsigned int)ARRAY_SIZE(ctx->ops));
	ctx->ops[ctx->nops++] = op;
}

static int dcp_s2r_test_gapf_ready(struct device *dev)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dev, &ctx->dcp_dart);
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_GAPF);
	return 0;
}

static int dcp_s2r_test_ext_domains_on(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_EXT_DOMAINS_ON);
	/* As the real power-on does once the CPU reads on. */
	dcp->ext_idle_domains_off = false;
	return 0;
}

static int dcp_s2r_test_domains_off(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	dcp->s2r_domains_up = false;
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_DOMAINS_OFF);
	return ctx->domains_off_ret;
}

static int dcp_s2r_test_domains_on(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	ctx->domains_on_saw_up = dcp->s2r_domains_up;
	if (!ctx->domains_on_ret)
		dcp->s2r_domains_up = true;
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_DOMAINS_ON);
	return ctx->domains_on_ret;
}

static int dcp_s2r_test_power_dark(struct device *dev, bool dark)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dev, &ctx->disp_dart);
	KUNIT_EXPECT_FALSE(test, dark);
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_POWER_DARK_OFF);
	return 0;
}

static int dcp_s2r_test_display_streams(struct device *dev, u32 streams, bool on, bool flush)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_TRUE(test, on);
	KUNIT_EXPECT_FALSE(test, flush);
	if (dev == &ctx->dcp_dart) {
		ctx->dcp_streams = streams;
		dcp_s2r_test_push(ctx, DCP_S2R_TEST_DCP_STREAMS_ON);
	} else {
		KUNIT_EXPECT_PTR_EQ(test, dev, &ctx->disp_dart);
		ctx->disp_streams = streams;
		dcp_s2r_test_push(ctx, DCP_S2R_TEST_DISP_STREAMS_ON);
	}
	return ctx->streams_ret;
}

static int dcp_s2r_test_ext_rtkit_wake(struct apple_dcp *dcp, void __iomem *control, bool cycled)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	dcp_s2r_test_push(ctx, cycled ? DCP_S2R_TEST_EXT_RTKIT_CYCLED :
					DCP_S2R_TEST_EXT_RTKIT_SLEEP);
	return ctx->rtkit_wake_ret;
}

static int dcp_s2r_test_warm_rtkit_boot(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_WARM_RTKIT_BOOT);
	return 0;
}

static int dcp_s2r_test_t8103_13_5_rtkit_wake(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_T8103_13_5_RTKIT_WAKE);
	return ctx->rtkit_wake_ret;
}

static void dcp_s2r_test_put_darts(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	ctx->put_darts_calls++;
	dcp->s2r_dcp_dart = NULL;
	dcp->s2r_disp_dart = NULL;
}

static bool dcp_s2r_test_13_5_wanted(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	return true;
}

static void dcp_s2r_test_find_darts(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	dcp->s2r_dcp_dart = ctx->find_darts_missing_dcp ? NULL : &ctx->dcp_dart;
	dcp->s2r_disp_dart = &ctx->disp_dart;
}

static int dcp_s2r_test_13_5_a500(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	ctx->a500_calls++;
	return 0;
}

static int dcp_s2r_test_ext_withdraw_dptx(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	ctx->withdraw_saw_hpd_done = completion_done(&dcp->typec_iomfb_hpd_ready);
	ctx->withdraw_saw_crtc_off = READ_ONCE(dcp->typec_crtc_off);
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_EXT_WITHDRAW_DPTX);
	return 0;
}

static struct dcp_s2r_test_ctx *dcp_s2r_test_setup(struct kunit *test,
						   const struct apple_dcp_hw_data *hw)
{
	struct dcp_s2r_test_ctx *ctx = kunit_kzalloc(test, sizeof(*ctx), GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, ctx);
	ctx->dcp = kunit_kzalloc(test, sizeof(*ctx->dcp), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, ctx->dcp);

	ctx->node.name = "dcp";
	ctx->node.full_name = "dcp";
	ctx->dev.init_name = "dcp-s2r-test";
	ctx->dev.of_node = &ctx->node;
	ctx->dcp_dart.init_name = "dcp-s2r-dcp-dart";
	ctx->disp_dart.init_name = "dcp-s2r-disp-dart";

	spin_lock_init(&ctx->dcp->mode_state.lock);
	ctx->dcp->dev = &ctx->dev;
	ctx->dcp->hw = *hw;
	ctx->dcp->rtk = (struct apple_rtkit *)1;
	ctx->dcp->s2r_dcp_dart = &ctx->dcp_dart;
	ctx->dcp->s2r_disp_dart = &ctx->disp_dart;
	test->priv = ctx;

	kunit_activate_static_stub(test, dcp_s2r_dart_gapf_ready, dcp_s2r_test_gapf_ready);
	kunit_activate_static_stub(test, dcp_s2r_ext_domains_on, dcp_s2r_test_ext_domains_on);
	kunit_activate_static_stub(test, dcp_s2r_domains_on, dcp_s2r_test_domains_on);
	kunit_activate_static_stub(test, dcp_s2r_dart_power_dark, dcp_s2r_test_power_dark);
	kunit_activate_static_stub(test, dcp_s2r_dart_display_streams,
				   dcp_s2r_test_display_streams);
	kunit_activate_static_stub(test, dcp_s2r_ext_rtkit_wake, dcp_s2r_test_ext_rtkit_wake);
	kunit_activate_static_stub(test, dcp_s2r_warm_rtkit_boot, dcp_s2r_test_warm_rtkit_boot);
	kunit_activate_static_stub(test, dcp_external_withdraw_dptx_locked,
				   dcp_s2r_test_ext_withdraw_dptx);

	return ctx;
}

/*
 * T8103 DCPExt: dcp_s2r_ext_start() must not clear display_dark before
 * apple_dart_display_streams(s2r_disp_dart, ..., true, false) restores TTBR/TCR
 * and runs the post-restore TLB invalidation on dark exit.
 */
static void dcp_s2r_t8103_dcpext_wake_order(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, &apple_dcp_hw_t8103_dcpext);

	ctx->dcp->ext_idle_domains_off = true;
	atomic_set(&ctx->dcp->iomfb.opaque_x_state, IOMFB_OPAQUE_X_READY);
	KUNIT_ASSERT_EQ(test, dcp_s2r_ext_start(ctx->dcp, true), 0);
	KUNIT_EXPECT_EQ(test, atomic_read(&ctx->dcp->iomfb.opaque_x_state),
			IOMFB_OPAQUE_X_READY);
	KUNIT_EXPECT_FALSE(test, ctx->dcp->ext_idle_domains_off);
	KUNIT_EXPECT_EQ(test, ctx->nops, 5U);
	KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_GAPF);
	KUNIT_EXPECT_EQ(test, ctx->ops[1], DCP_S2R_TEST_EXT_DOMAINS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[2], DCP_S2R_TEST_DCP_STREAMS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[3], DCP_S2R_TEST_DISP_STREAMS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[4], DCP_S2R_TEST_EXT_RTKIT_CYCLED);
	KUNIT_EXPECT_EQ(test, ctx->dcp_streams, dcp_s2r_t8103_ext.dcp_streams);
	KUNIT_EXPECT_EQ(test, ctx->disp_streams, dcp_s2r_t8103_ext.disp_streams);

	ctx->nops = 0;
	ctx->dcp->ext_idle_domains_off = true;
	KUNIT_ASSERT_EQ(test, dcp_s2r_ext_start(ctx->dcp, false), 0);
	KUNIT_EXPECT_FALSE(test, ctx->dcp->ext_idle_domains_off);
	KUNIT_EXPECT_EQ(test, ctx->nops, 5U);
	KUNIT_EXPECT_EQ(test, ctx->ops[2], DCP_S2R_TEST_DCP_STREAMS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[3], DCP_S2R_TEST_DISP_STREAMS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[4], DCP_S2R_TEST_EXT_RTKIT_SLEEP);
}

/* External DCPs without s2r_disp_dart_with_dcp clear dark mode after domain power-on. */
static void dcp_s2r_t8140_dcpext_wake_order(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, &apple_dcp_hw_t8140_external);

	KUNIT_ASSERT_EQ(test, dcp_s2r_ext_start(ctx->dcp, true), 0);
	KUNIT_EXPECT_EQ(test, ctx->nops, 5U);
	KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_GAPF);
	KUNIT_EXPECT_EQ(test, ctx->ops[1], DCP_S2R_TEST_EXT_DOMAINS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[2], DCP_S2R_TEST_POWER_DARK_OFF);
	KUNIT_EXPECT_EQ(test, ctx->ops[3], DCP_S2R_TEST_DCP_STREAMS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[4], DCP_S2R_TEST_EXT_RTKIT_CYCLED);
	KUNIT_EXPECT_EQ(test, ctx->dcp_streams, dcp_s2r_t8140.dcp_streams);
}

/* T8103 internal DCP warm restart keeps the same wake ordering. */
static void dcp_s2r_t8103_warm_restart_wake_order(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, &apple_dcp_hw_t8103);

	/*
	 * Only a firmware 27 panel sends the opaque-X property again after a
	 * warm restart (iomfb_opaque_x_restarted()); this pipe keeps its state.
	 */
	atomic_set(&ctx->dcp->iomfb.opaque_x_state, IOMFB_OPAQUE_X_READY);
	WRITE_ONCE(ctx->dcp->panel_curve_checked, true);
	KUNIT_ASSERT_EQ(test, dcp_s2r_warm_restart(ctx->dcp), 0);
	KUNIT_EXPECT_EQ(test, atomic_read(&ctx->dcp->iomfb.opaque_x_state),
			IOMFB_OPAQUE_X_READY);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(ctx->dcp->panel_curve_checked));
	KUNIT_EXPECT_EQ(test, ctx->nops, 4U);
	KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_DOMAINS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[1], DCP_S2R_TEST_DCP_STREAMS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[2], DCP_S2R_TEST_DISP_STREAMS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[3], DCP_S2R_TEST_WARM_RTKIT_BOOT);
	KUNIT_EXPECT_EQ(test, ctx->dcp_streams, dcp_s2r_t8103.dcp_streams);
	KUNIT_EXPECT_EQ(test, ctx->disp_streams, dcp_s2r_t8103.disp_streams);
}

/*
 * T8142 DCPExt on firmware 27.2 sends the opaque-X property (0x4f); restarting
 * its firmware in dcp_s2r_ext_start() drops that state so it is sent again.
 * Pipes without opaque-X (T8103) leave opaque_x_state untouched.
 */
static void dcp_s2r_t8142_dcpext_wake_resets_opaque_x(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, &apple_dcp_hw_t8142_dcpext);
	struct apple_dcp *dcp = ctx->dcp;

	dcp->fw_compat = DCP_FIRMWARE_V_27_0;
	dcp->v27_methods = iomfb_v27_methods("27.2.0");
	dcp_set_xrgb_alpha(dcp, dcp->fw_compat);
	KUNIT_ASSERT_EQ(test, iomfb_v27_opaque_x_id(dcp), 0x4fU);
	atomic_set(&dcp->iomfb.opaque_x_state, IOMFB_OPAQUE_X_READY);

	KUNIT_ASSERT_EQ(test, dcp_s2r_ext_start(dcp, true), 0);
	KUNIT_EXPECT_EQ(test, atomic_read(&dcp->iomfb.opaque_x_state),
			IOMFB_OPAQUE_X_WAITING);

	atomic_set(&dcp->iomfb.opaque_x_state, IOMFB_OPAQUE_X_READY);
	KUNIT_ASSERT_EQ(test, dcp_s2r_ext_start(dcp, false), 0);
	KUNIT_EXPECT_EQ(test, atomic_read(&dcp->iomfb.opaque_x_state),
			IOMFB_OPAQUE_X_WAITING);
}

/*
 * T8142 DCPExt (V27 Type-C): DPMS power-off keeps DPTX up, so deep-sleep
 * dcp_external_stop_locked() is what drops the link. It must reinitialize
 * typec_iomfb_hpd_ready and mark typec_crtc_off before lowering HPD so
 * resume waits for IOMFB's fresh VideoInterface/HPD before powering on and
 * setting the mode, and the synthetic unplug does not drop the connector.
 */
static void dcp_s2r_t8142_dcpext_stop_rearms_hpd_ready(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, &apple_dcp_hw_t8142_dcpext);
	struct apple_dcp *dcp = ctx->dcp;

	mutex_init(&dcp->external_lock);
	mutex_init(&dcp->hpd_mutex);
	mutex_init(&dcp->iomfb.lock);
	init_completion(&dcp->typec_iomfb_hpd_ready);
	complete_all(&dcp->typec_iomfb_hpd_ready);

	dcp->fw_compat = DCP_FIRMWARE_V_27_0;
	dcp->fixed_connector_type = DRM_MODE_CONNECTOR_USB;
	dcp->typec_cable_connected = true;
	dcp->dptxport[0].enabled = true;
	dcp->dptxport[0].connected = true;

	scoped_guard(mutex, &dcp->external_lock)
		KUNIT_ASSERT_EQ(test, dcp_external_stop_locked(dcp, dcp->external_generation), 0);

	KUNIT_EXPECT_EQ(test, ctx->nops, 1U);
	KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_EXT_WITHDRAW_DPTX);
	KUNIT_EXPECT_FALSE(test, ctx->withdraw_saw_hpd_done);
	KUNIT_EXPECT_TRUE(test, ctx->withdraw_saw_crtc_off);
	KUNIT_EXPECT_FALSE(test, completion_done(&dcp->typec_iomfb_hpd_ready));
	KUNIT_EXPECT_FALSE(test, dcp->dptxport[0].connected);
	KUNIT_EXPECT_TRUE(test, dcp->external_stopped);
	KUNIT_EXPECT_TRUE(test, dcp->typec_crtc_off);
}

/*
 * Retained external H17P pipes handle unplugs through dcp_external_hotplug()
 * while presentation is paused; link withdrawal must not pre-set
 * typec_crtc_off or disturb typec_iomfb_hpd_ready.
 */
static void dcp_s2r_t8140_retained_ext_stop_unchanged(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, &apple_dcp_hw_t8140_external);
	struct apple_dcp *dcp = ctx->dcp;

	mutex_init(&dcp->external_lock);
	mutex_init(&dcp->hpd_mutex);
	mutex_init(&dcp->iomfb.lock);
	init_completion(&dcp->typec_iomfb_hpd_ready);
	complete_all(&dcp->typec_iomfb_hpd_ready);

	dcp->fw_compat = DCP_FIRMWARE_H17P;
	dcp->fixed_connector_type = DRM_MODE_CONNECTOR_USB;
	dcp->typec_cable_connected = true;
	dcp->dptxport[0].enabled = true;
	dcp->dptxport[0].connected = true;

	scoped_guard(mutex, &dcp->external_lock)
		KUNIT_ASSERT_EQ(test, dcp_external_stop_locked(dcp, dcp->external_generation), 0);

	KUNIT_EXPECT_EQ(test, ctx->nops, 1U);
	KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_EXT_WITHDRAW_DPTX);
	KUNIT_EXPECT_TRUE(test, ctx->withdraw_saw_hpd_done);
	KUNIT_EXPECT_FALSE(test, ctx->withdraw_saw_crtc_off);
	KUNIT_EXPECT_TRUE(test, completion_done(&dcp->typec_iomfb_hpd_ready));
	KUNIT_EXPECT_FALSE(test, dcp->dptxport[0].connected);
	KUNIT_EXPECT_TRUE(test, dcp->external_stopped);
	KUNIT_EXPECT_TRUE(test, dcp->typec_crtc_off);
}

static int dcp_s2r_test_500(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	ctx->a500_calls++;
	return 0;
}

/*
 * set_power_state(0)'s chain: with power_d572 the firmware's D572(0) has come by the time it
 * returns (on time, or late after a timeout), and with power_leaves_call its last call is
 * still unanswered.
 */
static int dcp_s2r_test_power(struct apple_dcp *dcp, bool on, bool named_calls, bool oob)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	KUNIT_EXPECT_FALSE(test, on);
	ctx->power_calls++;
	if (ctx->power_leaves_call)
		dcp->ch_cmd.depth = 1;
	if (ctx->power_d572)
		dcp_s2r_dart_power(dcp, 0);
	return ctx->power_ret;
}

static const struct dcp_s2r_test_ops dcp_s2r_test_short_d572 = {
	.d572_timeout_ms = 20,
};

static int dcp_s2r_test_rtkit_idle(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	ctx->idle_calls++;
	return ctx->idle_ret;
}

static bool dcp_s2r_test_rtkit_crashed(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	return ctx->rtkit_crashed;
}

static void dcp_s2r_test_idle_undo(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	ctx->undo_calls++;
}

static struct dcp_s2r_test_ctx *dcp_s2r_quiesce_test_setup(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, &apple_dcp_hw_t8140);
	struct apple_dcp *dcp = ctx->dcp;

	/*
	 * dcp_s2r_quiesce() runs dcp_s2r_put_darts() on entry and error; clear
	 * the unreferenced dummy device pointers from dcp_s2r_test_setup().
	 */
	dcp->s2r_dcp_dart = NULL;
	dcp->s2r_disp_dart = NULL;
	dcp->coproc_reg = (void __iomem *)ctx->coproc_regs;
	dcp->s2r_refused_off = true;
	mutex_init(&dcp->s2r_dart_lock);
	init_completion(&dcp->s2r_dart_done);
	init_waitqueue_head(&dcp->channels_idle_wq);

	ctx->coproc_regs[APPLE_DCP_COPROC_CPU_CONTROL / sizeof(u32)] =
		APPLE_DCP_COPROC_CPU_CONTROL_RUN;
	ctx->coproc_regs[APPLE_DCP_COPROC_CPU_STATUS / sizeof(u32)] =
		APPLE_DCP_COPROC_CPU_STATUS_IDLE | APPLE_DCP_COPROC_CPU_STATUS_STOPPED;

	kunit_activate_static_stub(test, dcp_s2r_500, dcp_s2r_test_500);
	kunit_activate_static_stub(test, dcp_s2r_rtkit_idle, dcp_s2r_test_rtkit_idle);
	kunit_activate_static_stub(test, dcp_s2r_rtkit_crashed, dcp_s2r_test_rtkit_crashed);
	kunit_activate_static_stub(test, dcp_s2r_idle_undo, dcp_s2r_test_idle_undo);
	kunit_activate_static_stub(test, dcp_s2r_power, dcp_s2r_test_power);

	return ctx;
}

/* A sleep that sends set_power_state(0): the display on, the firmware not crashed. */
static struct dcp_s2r_test_ctx *dcp_s2r_quiesce_power_setup(struct kunit *test, int power_ret,
							    bool d572)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_quiesce_test_setup(test);

	ctx->dcp->s2r_refused_off = false;
	ctx->dcp->s2r_test_ops = &dcp_s2r_test_short_d572;
	ctx->power_ret = power_ret;
	ctx->power_d572 = d572;
	ctx->idle_ret = 0;
	ctx->rtkit_crashed = false;
	return ctx;
}

/*
 * A refused RTKit idle must not send a second apple_rtkit_idle_with() while AP
 * power may already be idle: fail straight into the undo path and leave the
 * running firmware marked s2r_refused_off.
 */
static void dcp_s2r_quiesce_refused_idle_no_retry(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_quiesce_test_setup(test);
	u32 status = 0;

	ctx->idle_ret = -ETIME;
	ctx->rtkit_crashed = false;

	KUNIT_EXPECT_EQ(test, dcp_s2r_quiesce(ctx->dcp, &status), -ETIME);
	KUNIT_EXPECT_EQ(test, ctx->idle_calls, 1U);
	KUNIT_EXPECT_EQ(test, ctx->undo_calls, 1U);
	KUNIT_EXPECT_TRUE(test, ctx->dcp->s2r_refused_off);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(ctx->dcp->crashed));
}

/*
 * If RTKit reports a crash during the idle attempt, do not send AP on or leave
 * s2r_refused_off pretending the firmware is still running.
 */
static void dcp_s2r_quiesce_crashed_idle_skips_undo(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_quiesce_test_setup(test);
	u32 status = 0;

	ctx->idle_ret = -ETIME;
	ctx->rtkit_crashed = true;
	ctx->dcp->s2r_refused_off = true;

	KUNIT_EXPECT_EQ(test, dcp_s2r_quiesce(ctx->dcp, &status), -ETIME);
	KUNIT_EXPECT_EQ(test, ctx->idle_calls, 1U);
	KUNIT_EXPECT_EQ(test, ctx->undo_calls, 0U);
	KUNIT_EXPECT_FALSE(test, ctx->dcp->s2r_refused_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(ctx->dcp->crashed));
}

/*
 * set_power_state(0) answered after its time, its D572 come: the display is off as on
 * time, and the stop goes on to A500 and idle with the firmware not marked crashed.
 */
static void dcp_s2r_quiesce_late_power_off_continues(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_quiesce_power_setup(test, -ETIMEDOUT, true);
	u32 status = 0;

	KUNIT_EXPECT_EQ(test, dcp_s2r_quiesce(ctx->dcp, &status), 0);
	KUNIT_EXPECT_EQ(test, ctx->power_calls, 1U);
	KUNIT_EXPECT_EQ(test, ctx->a500_calls, 1U);
	KUNIT_EXPECT_EQ(test, ctx->idle_calls, 1U);
	KUNIT_EXPECT_FALSE(test, ctx->dcp->s2r_refused_off);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(ctx->dcp->crashed));
}

/* Late and no D572 either: the display isn't known to be off, as before. */
static void dcp_s2r_quiesce_late_power_off_no_d572(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_quiesce_power_setup(test, -ETIMEDOUT, false);
	u32 status = 0;

	KUNIT_EXPECT_EQ(test, dcp_s2r_quiesce(ctx->dcp, &status), -ETIMEDOUT);
	KUNIT_EXPECT_EQ(test, ctx->a500_calls, 0U);
	KUNIT_EXPECT_FALSE(test, ctx->dcp->s2r_refused_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(ctx->dcp->crashed));
}

/* A firmware that crashed gets no wait. */
static void dcp_s2r_quiesce_power_off_crashed_no_wait(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_quiesce_power_setup(test, -ETIMEDOUT, true);
	u32 status = 0;

	ctx->rtkit_crashed = true;
	KUNIT_EXPECT_EQ(test, dcp_s2r_quiesce(ctx->dcp, &status), -ETIMEDOUT);
	KUNIT_EXPECT_EQ(test, ctx->a500_calls, 0U);
	KUNIT_EXPECT_FALSE(test, ctx->dcp->s2r_refused_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(ctx->dcp->crashed));
}

/*
 * D572 come but set_power_state(0) still unanswered: no A500 on the busy channel. Refused
 * with the display off and the firmware left running, so the next sleep needs no second
 * power-off.
 */
static void dcp_s2r_quiesce_late_power_off_call_pending(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_quiesce_power_setup(test, -ETIMEDOUT, true);
	u32 status = 0;

	ctx->power_leaves_call = true;
	KUNIT_EXPECT_EQ(test, dcp_s2r_quiesce(ctx->dcp, &status), -ETIMEDOUT);
	KUNIT_EXPECT_EQ(test, ctx->a500_calls, 0U);
	KUNIT_EXPECT_EQ(test, ctx->undo_calls, 0U);
	KUNIT_EXPECT_TRUE(test, ctx->dcp->s2r_refused_off);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(ctx->dcp->crashed));
}

/* On time, as before: one wait, no late path. */
static void dcp_s2r_quiesce_power_off_on_time(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_quiesce_power_setup(test, 0, true);
	u32 status = 0;

	KUNIT_EXPECT_EQ(test, dcp_s2r_quiesce(ctx->dcp, &status), 0);
	KUNIT_EXPECT_EQ(test, ctx->a500_calls, 1U);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(ctx->dcp->crashed));
}

static void dcp_s2r_quiesce_idle_success(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_quiesce_test_setup(test);
	u32 status = 0;

	ctx->idle_ret = 0;
	ctx->rtkit_crashed = false;

	KUNIT_EXPECT_EQ(test, dcp_s2r_quiesce(ctx->dcp, &status), 0);
	KUNIT_EXPECT_EQ(test, ctx->idle_calls, 1U);
	KUNIT_EXPECT_EQ(test, ctx->undo_calls, 0U);
	KUNIT_EXPECT_FALSE(test, ctx->dcp->s2r_refused_off);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(ctx->dcp->crashed));
	KUNIT_EXPECT_EQ(test, status,
			(u32)(APPLE_DCP_COPROC_CPU_STATUS_IDLE |
			      APPLE_DCP_COPROC_CPU_STATUS_STOPPED));
}

static bool dcp_s2r_test_sleep_tested_false(const char *compat)
{
	struct kunit *test = kunit_get_current_test();

	KUNIT_EXPECT_STREQ(test, compat, "apple,t6020-sleep");
	return false;
}

static bool dcp_s2r_test_sleep_tested_true(const char *compat)
{
	struct kunit *test = kunit_get_current_test();

	KUNIT_EXPECT_STREQ(test, compat, "apple,t6020-sleep");
	return true;
}

/* Check the board gate after selecting the external processor's layout. */
static void dcp_s2r_t6020_gated_by_sleep_tested(struct kunit *test)
{
	struct property power = { .name = "apple,display-power" };
	struct device_node node = {
		.name = "dcpext",
		.full_name = "dcpext",
		.properties = &power,
	};
	struct device dev = { .init_name = "dcp-s2r-t6020-gate-test", .of_node = &node };
	struct apple_dcp *dcp = kunit_kzalloc(test, sizeof(*dcp), GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, dcp);
	dcp->dev = &dev;
	dcp->fw_compat = DCP_FIRMWARE_V_27_0;
	dcp->v27_methods = iomfb_v27_methods("27.2.0");
	KUNIT_ASSERT_NOT_NULL(test, dcp->v27_methods);
	dcp->index = 1;
	dcp->fixed_connector_type = DRM_MODE_CONNECTOR_USB;

	kunit_activate_static_stub(test, dcp_s2r_sleep_tested, dcp_s2r_test_sleep_tested_false);
	dcp->hw = apple_dcp_hw_t6020;
	dcp_s2r_gate_static_layout(dcp);
	KUNIT_EXPECT_FALSE(test, dcp->hw.s2r);
	dcp->hw = apple_dcp_hw_t6020_dcpext;
	dcp_s2r_t6020_ext_init(dcp);
	dcp_s2r_gate_static_layout(dcp);
	KUNIT_EXPECT_FALSE(test, dcp_s2r_ext_capable(dcp));
	KUNIT_EXPECT_FALSE(test, dcp_ext_idle_capable(dcp));

	/* The board gate does not apply to T8142. */
	dcp->hw = apple_dcp_hw_t8142;
	dcp_s2r_gate_static_layout(dcp);
	KUNIT_EXPECT_TRUE(test, dcp->hw.s2r);
	dcp->hw = apple_dcp_hw_t8142_dcpext;
	dcp_s2r_gate_static_layout(dcp);
	KUNIT_EXPECT_TRUE(test, dcp_s2r_ext_capable(dcp));

	kunit_activate_static_stub(test, dcp_s2r_sleep_tested, dcp_s2r_test_sleep_tested_true);
	dcp->hw = apple_dcp_hw_t6020;
	dcp_s2r_gate_static_layout(dcp);
	KUNIT_EXPECT_TRUE(test, dcp->hw.s2r);
	dcp->hw = apple_dcp_hw_t6020_dcpext;
	dcp_s2r_t6020_ext_init(dcp);
	dcp_s2r_gate_static_layout(dcp);
	KUNIT_EXPECT_TRUE(test, dcp_s2r_ext_capable(dcp));
	KUNIT_EXPECT_TRUE(test, dcp_ext_idle_capable(dcp));

	/* Keep 13.5 restart available without enabling the firmware-27 stop. */
	dcp->fw_compat = DCP_FIRMWARE_V_13_5;
	dcp->hw = apple_dcp_hw_t6020;
	dcp_s2r_gate_static_layout(dcp);
	KUNIT_EXPECT_FALSE(test, dcp->hw.s2r);
	KUNIT_EXPECT_PTR_EQ(test, dcp_s2r_13_5_layout(dcp), &dcp_s2r_t6020);

	dcp->fw_compat = DCP_FIRMWARE_H17P;
	dcp->hw = apple_dcp_hw_t8142;
	dcp_s2r_gate_static_layout(dcp);
	KUNIT_EXPECT_FALSE(test, dcp->hw.s2r);
	dcp->hw = apple_dcp_hw_t8142_dcpext;
	dcp_s2r_gate_static_layout(dcp);
	KUNIT_EXPECT_TRUE(test, dcp_s2r_ext_capable(dcp));
}

/* A phandle into the wrong PMGR must not arm a stop it cannot restart. */
static void dcp_s2r_south_pmgr_layout(struct kunit *test)
{
	static const struct {
		const char *node;
		u32 index;
		enum dcp_firmware_version fw;
		u32 cpu, fe, sys;
		bool ext_idle;
	} cases[] = {
		{ "dcp2", 3, DCP_FIRMWARE_V_13_5, 0x1e8, 0x1e0, 0x1d0 },
		{ "dcp3", 4, DCP_FIRMWARE_V_13_5, 0x238, 0x230, 0x220 },
		{ "dcp-wrong-bank", 3, DCP_FIRMWARE_V_13_5 },
		{ "dcp2", 5, DCP_FIRMWARE_V_13_5 },
		{ "dcp-wrong-bank", 3, DCP_FIRMWARE_V_27_0 },
		{ "dcp2", 3, DCP_FIRMWARE_V_27_0, 0x1e8, 0x1e0, 0x1d0, .ext_idle = true },
		{ "dcp3", 4, DCP_FIRMWARE_V_27_0, 0x238, 0x230, 0x220, .ext_idle = true },
		{ "dcp-base", 1, DCP_FIRMWARE_V_27_0, .ext_idle = true },
		{ "dcp-base", 2, DCP_FIRMWARE_V_27_0, .ext_idle = true },
	};
	struct device_node *root;
	struct device dev = { .init_name = "dcp-south-pmgr-test" };
	struct apple_dcp *dcp = kunit_kzalloc(test, sizeof(*dcp), GFP_KERNEL);
	u32 na, ns;
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, dcp);
	dcp->dev = &dev;
	/* The fixture has the same root cell sizes as the Apple trees and QEMU virt. */
	if (of_property_read_u32(of_root, "#address-cells", &na) || na != 2 ||
	    of_property_read_u32(of_root, "#size-cells", &ns) || ns != 2)
		kunit_skip(test, "fixture requires a 64-bit root address and size");
	dcp->fixed_connector_type = DRM_MODE_CONNECTOR_USB;
	dcp->v27_methods = iomfb_v27_methods("27.2.0");
	KUNIT_ASSERT_NOT_NULL(test, dcp->v27_methods);
	KUNIT_ASSERT_EQ(test, of_overlay_apply_kunit(test, dcp_south_pmgr_test), 0);
	root = of_find_node_by_path("/dcp-south-pmgr-test");
	KUNIT_ASSERT_NOT_NULL(test, root);
	of_node_put_kunit(test, root);

	kunit_activate_static_stub(test, dcp_s2r_sleep_tested, dcp_s2r_test_sleep_tested_true);
	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		const struct dcp_s2r_layout *l;

		dev.of_node = of_get_child_by_name(root, cases[i].node);
		KUNIT_ASSERT_NOT_NULL(test, dev.of_node);
		of_node_put_kunit(test, dev.of_node);
		dcp->hw = apple_dcp_hw_t6020_dcpext;
		dcp->fw_compat = cases[i].fw;
		dcp->index = cases[i].index;
		dcp_s2r_t6020_ext_init(dcp);
		dcp_s2r_gate_static_layout(dcp);
		dcp_s2r_check_dt(dcp);
		l = dcp_s2r_13_5_layout(dcp);
		if (cases[i].fw == DCP_FIRMWARE_V_13_5 && cases[i].cpu) {
			KUNIT_ASSERT_NOT_NULL(test, l);
			KUNIT_EXPECT_EQ(test, l->disp_cpu, cases[i].cpu);
			KUNIT_EXPECT_EQ(test, l->disp_fe, cases[i].fe);
			KUNIT_EXPECT_EQ(test, l->disp_sys, cases[i].sys);
		} else {
			KUNIT_EXPECT_NULL(test, l);
		}
		if (cases[i].fw == DCP_FIRMWARE_V_27_0 && cases[i].cpu) {
			const struct dcp_s2r_layout *s2r = dcp_s2r_layout(dcp);

			KUNIT_ASSERT_NOT_NULL(test, s2r);
			KUNIT_EXPECT_EQ(test, s2r->disp_cpu, cases[i].cpu);
			KUNIT_EXPECT_EQ(test, s2r->disp_fe, cases[i].fe);
			KUNIT_EXPECT_EQ(test, s2r->disp_sys, cases[i].sys);
			KUNIT_EXPECT_EQ(test, s2r->dcp_streams, (u32)BIT(5));
			KUNIT_EXPECT_EQ(test, s2r->disp_streams, (u32)(BIT(0) | BIT(4)));
		}
		KUNIT_EXPECT_EQ(test, dcp_s2r_ext_capable(dcp), cases[i].ext_idle);
		KUNIT_EXPECT_EQ(test, dcp_ext_idle_capable(dcp), cases[i].ext_idle);
	}

	/* Untested T602x boards keep DISPEXT2/3 firmware-27 S2R gated off. */
	kunit_activate_static_stub(test, dcp_s2r_sleep_tested, dcp_s2r_test_sleep_tested_false);
	dev.of_node = of_get_child_by_name(root, "dcp2");
	KUNIT_ASSERT_NOT_NULL(test, dev.of_node);
	of_node_put_kunit(test, dev.of_node);
	dcp->hw = apple_dcp_hw_t6020_dcpext;
	dcp->fw_compat = DCP_FIRMWARE_V_27_0;
	dcp->index = 3;
	dcp_s2r_t6020_ext_init(dcp);
	dcp_s2r_gate_static_layout(dcp);
	dcp_s2r_check_dt(dcp);
	KUNIT_EXPECT_FALSE(test, dcp_s2r_ext_capable(dcp));
	KUNIT_EXPECT_FALSE(test, dcp_ext_idle_capable(dcp));
}

/* T8103 13.5 layout and external-processor selection. */
static void dcp_s2r_t8103_13_5_layout(struct kunit *test)
{
	struct device_node node = { .name = "dcp", .full_name = "dcp" };
	struct device dev = { .init_name = "dcp-t8103-13-5-test", .of_node = &node };
	struct apple_dcp *dcp = kunit_kzalloc(test, sizeof(*dcp), GFP_KERNEL);
	const struct dcp_s2r_layout *l;

	KUNIT_ASSERT_NOT_NULL(test, dcp);
	dcp->dev = &dev;

	dcp->hw = apple_dcp_hw_t8103;
	dcp->fw_compat = DCP_FIRMWARE_V_13_5;
	l = dcp_s2r_13_5_layout(dcp);
	KUNIT_ASSERT_PTR_EQ(test, l, &dcp_s2r_t8103);
	KUNIT_EXPECT_EQ(test, l->disp_cpu, 0x10018U);
	KUNIT_EXPECT_EQ(test, l->disp_fe, 0x360U);
	KUNIT_EXPECT_EQ(test, l->disp_sys, 0U);
	KUNIT_EXPECT_FALSE(test, dcp_s2r_13_5_is_ext(dcp));

	/* Missing apple,display-power clears hw.s2r and disables 13.5 S2R. */
	dcp->hw.s2r = false;
	KUNIT_EXPECT_NULL(test, dcp_s2r_13_5_layout(dcp));

	/* Firmware 27 does not take the 13.5 path. */
	dcp->hw = apple_dcp_hw_t8103;
	dcp->fw_compat = DCP_FIRMWARE_V_27_0;
	KUNIT_EXPECT_NULL(test, dcp_s2r_13_5_layout(dcp));

	/* T8103 DCPEXT sets s2r_ext (not external_processor). */
	dcp->hw = apple_dcp_hw_t8103_dcpext;
	dcp->fw_compat = DCP_FIRMWARE_V_13_5;
	l = dcp_s2r_13_5_layout(dcp);
	KUNIT_ASSERT_PTR_EQ(test, l, &dcp_s2r_t8103_ext);
	KUNIT_EXPECT_EQ(test, l->disp_cpu, 0x378U);
	KUNIT_EXPECT_EQ(test, l->disp_fe, 0x368U);
	KUNIT_EXPECT_EQ(test, l->disp_sys, 0U);
	KUNIT_EXPECT_TRUE(test, dcp_s2r_13_5_is_ext(dcp));

	dcp->hw.s2r_ext = false;
	KUNIT_EXPECT_NULL(test, dcp_s2r_13_5_layout(dcp));
}

/* T8112 13.5 layout and external-processor selection. */
static void dcp_s2r_t8112_13_5_layout(struct kunit *test)
{
	struct device_node node = { .name = "dcp", .full_name = "dcp" };
	struct device dev = { .init_name = "dcp-t8112-13-5-test", .of_node = &node };
	struct apple_dcp *dcp = kunit_kzalloc(test, sizeof(*dcp), GFP_KERNEL);
	const struct dcp_s2r_layout *l;

	KUNIT_ASSERT_NOT_NULL(test, dcp);
	dcp->dev = &dev;

	dcp->hw = apple_dcp_hw_t8112;
	dcp->fw_compat = DCP_FIRMWARE_V_13_5;
	l = dcp_s2r_13_5_layout(dcp);
	KUNIT_ASSERT_PTR_EQ(test, l, &dcp_s2r_t8112);
	KUNIT_EXPECT_EQ(test, l->disp_cpu, 0x10000U);
	KUNIT_EXPECT_EQ(test, l->disp_fe, 0x378U);
	KUNIT_EXPECT_EQ(test, l->disp_sys, 0x370U);
	KUNIT_EXPECT_FALSE(test, dcp_s2r_13_5_is_ext(dcp));

	/* Primary DCP driving HDMI-A (e.g. J473) routes through the external 13.5 path. */
	dcp->fixed_connector_type = DRM_MODE_CONNECTOR_HDMIA;
	KUNIT_EXPECT_TRUE(test, dcp_s2r_13_5_is_ext(dcp));
	dcp->fixed_connector_type = DRM_MODE_CONNECTOR_Unknown;

	/* Missing apple,display-power clears hw.s2r and disables 13.5 S2R. */
	dcp->hw.s2r = false;
	KUNIT_EXPECT_NULL(test, dcp_s2r_13_5_layout(dcp));

	/* Firmware 27 does not take the 13.5 path. */
	dcp->hw = apple_dcp_hw_t8112;
	dcp->fw_compat = DCP_FIRMWARE_V_27_0;
	KUNIT_EXPECT_NULL(test, dcp_s2r_13_5_layout(dcp));

	/* T8112 DCPEXT sets s2r_ext (not external_processor). */
	dcp->hw = apple_dcp_hw_t8112_dcpext;
	dcp->fw_compat = DCP_FIRMWARE_V_13_5;
	l = dcp_s2r_13_5_layout(dcp);
	KUNIT_ASSERT_PTR_EQ(test, l, &dcp_s2r_t8112_ext);
	KUNIT_EXPECT_EQ(test, l->disp_cpu, 0x3c8U);
	KUNIT_EXPECT_EQ(test, l->disp_fe, 0x388U);
	KUNIT_EXPECT_EQ(test, l->disp_sys, 0x380U);
	KUNIT_EXPECT_TRUE(test, dcp_s2r_13_5_is_ext(dcp));

	dcp->hw.s2r_ext = false;
	KUNIT_EXPECT_NULL(test, dcp_s2r_13_5_layout(dcp));
}

/*
 * T8103 13.5 resume must power-cycle domains on a refused sleep (!real), skip
 * domains_off on a real sleep, restore both T8020 DARTs before starting RTKit,
 * and run the M1 retaining-context RTKit wake handshake.
 */
static void dcp_s2r_t8103_13_5_resume_order(struct kunit *test)
{
	static const struct apple_dcp_hw_data *const hws[] = {
		&apple_dcp_hw_t8103,
		&apple_dcp_hw_t8103_dcpext,
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(hws); i++) {
		static const bool seq[] = { false, true, false, true };
		struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, hws[i]);
		struct apple_dcp *dcp = ctx->dcp;
		const struct dcp_s2r_layout *l = hws[i]->s2r_layout;
		unsigned int s;

		dcp->fw_compat = DCP_FIRMWARE_V_13_5;
		dcp->coproc_reg = (void __iomem *)ctx->coproc_regs;
		kunit_activate_static_stub(test, dcp_s2r_domains_off,
					   dcp_s2r_test_domains_off);
		kunit_activate_static_stub(test, dcp_s2r_13_5_t8103_rtkit_wake,
					   dcp_s2r_test_t8103_13_5_rtkit_wake);
		kunit_activate_static_stub(test, dcp_s2r_put_darts,
					   dcp_s2r_test_put_darts);

		/*
		 * Walk boot -> refused -> real -> refused -> real and confirm
		 * s2r_domains_up is always cleared before domains_on() and set
		 * afterwards, with domains_off() called only on refused sleeps.
		 */
		for (s = 0; s < ARRAY_SIZE(seq); s++) {
			bool real = seq[s];
			unsigned int idx = 0;

			ctx->nops = 0;
			ctx->put_darts_calls = 0;
			ctx->domains_on_saw_up = true;
			dcp->s2r_dcp_dart = &ctx->dcp_dart;
			dcp->s2r_disp_dart = &ctx->disp_dart;

			KUNIT_ASSERT_TRUE(test, dcp_s2r_13_5_t8103_resume(dcp, real));
			KUNIT_EXPECT_FALSE(test, ctx->domains_on_saw_up);
			KUNIT_EXPECT_TRUE(test, dcp->s2r_domains_up);
			KUNIT_EXPECT_EQ(test, ctx->nops, real ? 4U : 5U);
			if (!real)
				KUNIT_EXPECT_EQ(test, ctx->ops[idx++], DCP_S2R_TEST_DOMAINS_OFF);
			KUNIT_EXPECT_EQ(test, ctx->ops[idx++], DCP_S2R_TEST_DOMAINS_ON);
			KUNIT_EXPECT_EQ(test, ctx->ops[idx++], DCP_S2R_TEST_DCP_STREAMS_ON);
			KUNIT_EXPECT_EQ(test, ctx->ops[idx++], DCP_S2R_TEST_DISP_STREAMS_ON);
			KUNIT_EXPECT_EQ(test, ctx->ops[idx++], DCP_S2R_TEST_T8103_13_5_RTKIT_WAKE);
			KUNIT_EXPECT_EQ(test, ctx->dcp_streams, l->dcp_streams);
			KUNIT_EXPECT_EQ(test, ctx->disp_streams, l->disp_streams);
			KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 1U);
			KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->crashed));
			KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->sleep_cold_stopped));
		}
	}
}

/* Failed T8020 DART restore must abort before waking RTKit and mark the DCP stopped. */
static void dcp_s2r_t8103_13_5_resume_dart_fail(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, &apple_dcp_hw_t8103);
	struct apple_dcp *dcp = ctx->dcp;

	dcp->fw_compat = DCP_FIRMWARE_V_13_5;
	dcp->coproc_reg = (void __iomem *)ctx->coproc_regs;
	ctx->streams_ret = -EIO;
	kunit_activate_static_stub(test, dcp_s2r_domains_off, dcp_s2r_test_domains_off);
	kunit_activate_static_stub(test, dcp_s2r_13_5_t8103_rtkit_wake,
				   dcp_s2r_test_t8103_13_5_rtkit_wake);
	kunit_activate_static_stub(test, dcp_s2r_put_darts, dcp_s2r_test_put_darts);

	KUNIT_EXPECT_FALSE(test, dcp_s2r_13_5_t8103_resume(dcp, true));
	KUNIT_EXPECT_EQ(test, ctx->nops, 2U);
	KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_DOMAINS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[1], DCP_S2R_TEST_DCP_STREAMS_ON);
	KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 1U);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->crashed));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->sleep_cold_stopped));
}

/*
 * Missing DCP DART on T8103 13.5 suspend must refuse the sleep before
 * touching links, pipe_off/A500, or RTKit, and release any partial DART ref.
 */
static void dcp_s2r_t8103_13_5_suspend_missing_dcp_dart(struct kunit *test)
{
	static const struct apple_dcp_hw_data *const hws[] = {
		&apple_dcp_hw_t8103,
		&apple_dcp_hw_t8103_dcpext,
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(hws); i++) {
		struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, hws[i]);
		struct apple_dcp *dcp = ctx->dcp;

		dcp->fw_compat = DCP_FIRMWARE_V_13_5;
		dcp->coproc_reg = (void __iomem *)ctx->coproc_regs;
		dcp->pipe_off = false;
		ctx->coproc_regs[APPLE_DCP_COPROC_CPU_CONTROL / sizeof(u32)] =
			APPLE_DCP_COPROC_CPU_CONTROL_RUN;
		ctx->find_darts_missing_dcp = true;

		kunit_activate_static_stub(test, dcp_s2r_13_5_wanted,
					   dcp_s2r_test_13_5_wanted);
		kunit_activate_static_stub(test, dcp_s2r_find_darts,
					   dcp_s2r_test_find_darts);
		kunit_activate_static_stub(test, dcp_s2r_put_darts,
					   dcp_s2r_test_put_darts);
		kunit_activate_static_stub(test, dcp_s2r_13_5_a500,
					   dcp_s2r_test_13_5_a500);

		KUNIT_EXPECT_EQ(test, dcp_s2r_13_5_suspend(dcp), -ENODEV);
		KUNIT_EXPECT_FALSE(test, dcp->s2r_13_5_stopped);
		KUNIT_EXPECT_EQ(test, ctx->a500_calls, 0U);
		KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 1U);
		KUNIT_EXPECT_NULL(test, dcp->s2r_dcp_dart);
		KUNIT_EXPECT_NULL(test, dcp->s2r_disp_dart);
		KUNIT_EXPECT_EQ(test,
				ctx->coproc_regs[APPLE_DCP_COPROC_CPU_CONTROL / sizeof(u32)],
				(u32)APPLE_DCP_COPROC_CPU_CONTROL_RUN);
	}
}

/*
 * Missing DCP DART on T8103 13.5 resume must fail closed without starting
 * RTKit, release any partial DART ref, and mark the DCP crashed/stopped.
 */
static void dcp_s2r_t8103_13_5_resume_missing_dcp_dart(struct kunit *test)
{
	static const struct apple_dcp_hw_data *const hws[] = {
		&apple_dcp_hw_t8103,
		&apple_dcp_hw_t8103_dcpext,
	};
	static const bool modes[] = { false, true };
	unsigned int i, m;

	for (i = 0; i < ARRAY_SIZE(hws); i++) {
		for (m = 0; m < ARRAY_SIZE(modes); m++) {
			struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, hws[i]);
			struct apple_dcp *dcp = ctx->dcp;

			dcp->fw_compat = DCP_FIRMWARE_V_13_5;
			dcp->coproc_reg = (void __iomem *)ctx->coproc_regs;
			dcp->s2r_dcp_dart = NULL;
			dcp->s2r_disp_dart = &ctx->disp_dart;

			kunit_activate_static_stub(test, dcp_s2r_domains_off,
						   dcp_s2r_test_domains_off);
			kunit_activate_static_stub(test, dcp_s2r_13_5_t8103_rtkit_wake,
						   dcp_s2r_test_t8103_13_5_rtkit_wake);
			kunit_activate_static_stub(test, dcp_s2r_put_darts,
						   dcp_s2r_test_put_darts);

			KUNIT_EXPECT_FALSE(test, dcp_s2r_13_5_t8103_resume(dcp, modes[m]));
			KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
			KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 1U);
			KUNIT_EXPECT_NULL(test, dcp->s2r_dcp_dart);
			KUNIT_EXPECT_NULL(test, dcp->s2r_disp_dart);
			KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->crashed));
			KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->sleep_cold_stopped));
		}
	}
}

static void dcp_s2r_test_unused_work(struct work_struct *work)
{
}

/*
 * dcp_platform_remove() must unregister s2r_pm_nb (and hib_nb + cancel
 * hib_restore_work) before tearing down works or device state, and the
 * subsequent devres unwind must be an idempotent no-op.
 */
static void dcp_s2r_remove_unregisters_pm_notifiers(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, &apple_dcp_hw_t8142);
	struct apple_dcp *dcp = ctx->dcp;
	struct platform_device pdev = {};

	pdev.dev = ctx->dev;
	platform_set_drvdata(&pdev, dcp);
	dcp->dev = &pdev.dev;

	/* An external DCP without a session only needs its two works disabled. */
	dcp->external = true;
	INIT_DELAYED_WORK(&dcp->typec_reconnect_wq, dcp_s2r_test_unused_work);
	INIT_WORK(&dcp->external_work, dcp_s2r_test_unused_work);

	INIT_WORK(&dcp->s2r_prewarm_work, dcp_s2r_prewarm_work);
	INIT_WORK(&dcp->ext_link_work, dcp_ext_link_work);
	INIT_DELAYED_WORK(&dcp->ext_plug_wq, dcp_ext_plug_work);
	INIT_DELAYED_WORK(&dcp->s2r_prewarm_off_wq, dcp_s2r_prewarm_off_work);
	INIT_DELAYED_WORK(&dcp->dpms_ext_wq, dcp_dpms_ext_work);

	dcp->s2r_pm_nb.notifier_call = dcp_s2r_pm_notify;
	KUNIT_ASSERT_EQ(test, register_pm_notifier(&dcp->s2r_pm_nb), 0);
	dcp->s2r_pm_nb_registered = true;

#ifdef CONFIG_HIBERNATION
	int starting_before = atomic_read(&dcp_hib_ext_starting);
	int idle_before = atomic_read(&dcp_hib_ext_idle);

	INIT_WORK(&dcp->hib_restore_work, dcp_hib_restore_work);
	dcp->hib_nb.notifier_call = dcp_hib_pm_notify;
	dcp->hib_nb.priority = -5;
	KUNIT_ASSERT_EQ(test, register_pm_notifier(&dcp->hib_nb), 0);
	dcp->hib_nb_registered = true;
	dcp->hib_ext_start_pending = true;
	atomic_inc(&dcp_hib_ext_starting);
	dcp->hib_ext_idle_pending = true;
	atomic_inc(&dcp_hib_ext_idle);
#endif

	dcp_platform_remove(&pdev);

	KUNIT_EXPECT_FALSE(test, dcp->s2r_pm_nb_registered);
	KUNIT_EXPECT_EQ(test, unregister_pm_notifier(&dcp->s2r_pm_nb), -ENOENT);
	/* Idempotent repeat (as devm unwind runs after .remove()). */
	dcp_s2r_pm_unregister(dcp);
	KUNIT_EXPECT_FALSE(test, dcp->s2r_pm_nb_registered);

#ifdef CONFIG_HIBERNATION
	KUNIT_EXPECT_FALSE(test, dcp->hib_nb_registered);
	KUNIT_EXPECT_FALSE(test, dcp->hib_ext_start_pending);
	KUNIT_EXPECT_FALSE(test, dcp->hib_ext_idle_pending);
	KUNIT_EXPECT_EQ(test, atomic_read(&dcp_hib_ext_starting), starting_before);
	KUNIT_EXPECT_EQ(test, atomic_read(&dcp_hib_ext_idle), idle_before);
	KUNIT_EXPECT_EQ(test, unregister_pm_notifier(&dcp->hib_nb), -ENOENT);
	/* Idempotent repeat must not double-decrement barriers or unregister twice. */
	dcp_hib_release(dcp);
	KUNIT_EXPECT_FALSE(test, dcp->hib_nb_registered);
	KUNIT_EXPECT_EQ(test, atomic_read(&dcp_hib_ext_starting), starting_before);
	KUNIT_EXPECT_EQ(test, atomic_read(&dcp_hib_ext_idle), idle_before);
#endif
}

/*
 * T6000's external DCPs lose their power in a deep sleep as the internal one does: both
 * are stopped for it (hw.sleep_13_5), and only the external one, which has no panel,
 * gives its DPTX link back first.
 */
static void dcp_s2r_t6000_dcpext_sleep_13_5(struct kunit *test)
{
	struct apple_dcp *dcp = kunit_kzalloc(test, sizeof(*dcp), GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, dcp);
	dcp->fw_compat = DCP_FIRMWARE_V_13_5;

	dcp->hw = apple_dcp_hw_t6000_dcpext;
	KUNIT_EXPECT_TRUE(test, dcp->hw.sleep_13_5);
	KUNIT_EXPECT_TRUE(test, dcp->hw.sleep_dp2hdmi_off);
	/* Not the 13.5 restart path, which has no T6000 layout. */
	KUNIT_EXPECT_NULL(test, dcp_s2r_13_5_layout(dcp));
	KUNIT_EXPECT_TRUE(test, dcp_sleep_13_5_ext(dcp));
	/* A refused sleep power-cycles it and starts it with an IOP init, as the panel's. */
	KUNIT_EXPECT_TRUE(test, dcp_sleep_13_5_cold(dcp));

	dcp->hw = apple_dcp_hw_t6000;
	dcp->panel.width_mm = 302;
	KUNIT_EXPECT_TRUE(test, dcp->hw.sleep_13_5);
	KUNIT_EXPECT_FALSE(test, dcp_sleep_13_5_ext(dcp));
	KUNIT_EXPECT_TRUE(test, dcp_sleep_13_5_cold(dcp));
}

/* T6000 firmware-27 layout selection and indexed external layouts. */
static void dcp_s2r_t6000_layout(struct kunit *test)
{
	struct device_node node = { .name = "dcp", .full_name = "dcp" };
	struct device dev = { .init_name = "dcp-t6000-s2r-test", .of_node = &node };
	struct apple_dcp *dcp = kunit_kzalloc(test, sizeof(*dcp), GFP_KERNEL);
	const struct dcp_s2r_layout *l;
	static const struct {
		u32 index;
		u32 cpu;
		u32 fe;
	} ext_cases[] = {
		{ 1, 0x280, 0x258 },
		{ 2, 0x2a8, 0x260 },
		{ 3, 0x1e8, 0x1d0 },
		{ 4, 0x228, 0x210 },
	};
	unsigned int i;

	KUNIT_ASSERT_NOT_NULL(test, dcp);
	dcp->dev = &dev;

	/* Internal T6000 DCP: 27.2 uses dcp_s2r_t6000; 13.5 stays on sleep_13_5. */
	dcp->hw = apple_dcp_hw_t6000;
	dcp->fw_compat = DCP_FIRMWARE_V_27_0;
	dcp->v27_methods = iomfb_v27_methods("27.2.0");
	l = dcp_s2r_layout(dcp);
	KUNIT_ASSERT_PTR_EQ(test, l, &dcp_s2r_t6000);
	KUNIT_EXPECT_EQ(test, l->disp_cpu, 0x350U);
	KUNIT_EXPECT_EQ(test, l->disp_fe, 0x328U);
	KUNIT_EXPECT_EQ(test, l->disp_sys, 0U);
	KUNIT_EXPECT_EQ(test, l->dcp_streams, (u32)BIT(0));
	KUNIT_EXPECT_EQ(test, l->disp_streams, (u32)(BIT(0) | BIT(4)));
	KUNIT_EXPECT_TRUE(test, dcp_s2r_capable(dcp));

	dcp->fw_compat = DCP_FIRMWARE_V_13_5;
	KUNIT_EXPECT_FALSE(test, dcp_s2r_capable(dcp));
	KUNIT_EXPECT_NULL(test, dcp_s2r_13_5_layout(dcp));

	/* External T6000 DCPs index dcp_s2r_t6000_ext[0..3], not T8142's table. */
	dcp->hw = apple_dcp_hw_t6000_dcpext;
	dcp->fw_compat = DCP_FIRMWARE_V_27_0;
	for (i = 0; i < ARRAY_SIZE(ext_cases); i++) {
		dcp->index = ext_cases[i].index;
		l = dcp_s2r_layout(dcp);
		KUNIT_ASSERT_PTR_EQ(test, l, &dcp_s2r_t6000_ext[i]);
		KUNIT_EXPECT_EQ(test, l->disp_cpu, ext_cases[i].cpu);
		KUNIT_EXPECT_EQ(test, l->disp_fe, ext_cases[i].fe);
		KUNIT_EXPECT_EQ(test, l->disp_sys, 0U);
		KUNIT_EXPECT_EQ(test, l->dcp_streams, (u32)BIT(0));
		KUNIT_EXPECT_EQ(test, l->disp_streams, (u32)(BIT(0) | BIT(4)));
	}

	/* T8142 external indexed layouts keep resolving dcp_s2r_t8142_ext[0..1]. */
	dcp->hw = apple_dcp_hw_t8142_dcpext;
	dcp->index = 1;
	KUNIT_EXPECT_PTR_EQ(test, dcp_s2r_layout(dcp), &dcp_s2r_t8142_ext[0]);
	dcp->index = 2;
	KUNIT_EXPECT_PTR_EQ(test, dcp_s2r_layout(dcp), &dcp_s2r_t8142_ext[1]);
}

/*
 * An internal DCP whose firmware took the pipe down at start-up (broken or
 * absent panel) must skip set_power_state(0)/D572 during quiesce and skip
 * set_power_state(1)/D572 after warm restart on resume.
 */
static void dcp_s2r_pipe_off_since_start(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_quiesce_test_setup(test);
	struct apple_dcp *dcp = ctx->dcp;
	static const struct dcp_s2r_test_ops wake_ops = {
		.d572_timeout_ms = 20,
	};
	u32 status = 0;

	dcp->s2r_refused_off = false;
	dcp->hw = apple_dcp_hw_t6000;
	dcp->active = false;
	dcp_s2r_dart_power(dcp, 0);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->pipe_off));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->pipe_off_since_start));

	ctx->idle_ret = 0;
	KUNIT_EXPECT_EQ(test, dcp_s2r_quiesce(dcp, &status), 0);
	KUNIT_EXPECT_EQ(test, ctx->power_calls, 0U);
	KUNIT_EXPECT_EQ(test, ctx->a500_calls, 1U);
	KUNIT_EXPECT_EQ(test, ctx->idle_calls, 1U);

	dcp->s2r_test_ops = &wake_ops;
	KUNIT_EXPECT_EQ(test, dcp_s2r_display_on(dcp), 0);
	KUNIT_EXPECT_EQ(test, ctx->power_calls, 0U);
	KUNIT_EXPECT_EQ(test, ctx->nops, 1U);
	KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_DOMAINS_ON);
}

#ifdef CONFIG_HIBERNATION
struct dcp_hib_restore_test_work {
	struct apple_dcp dcp;
	atomic_t ran;
};

static void dcp_hib_restore_test_work_fn(struct work_struct *work)
{
	struct apple_dcp *dcp = container_of(work, struct apple_dcp,
					     hib_restore_work);
	struct dcp_hib_restore_test_work *tw =
		container_of(dcp, struct dcp_hib_restore_test_work, dcp);

	msleep(50);
	atomic_inc(&tw->ran);
}

/*
 * PM_RESTORE_PREPARE must mark dcp_hib_in_progress (paired with the existing
 * PM_POST_RESTORE clear) and flush any in-flight hib_restore_work before
 * hibernation_restore() quiesces devices.
 */
static void dcp_hib_restore_prepare_pm_notify(struct kunit *test)
{
	struct dcp_hib_restore_test_work *tw;
	struct apple_dcp *dcp;
	bool prev_hib = READ_ONCE(dcp_hib_in_progress);

	tw = kunit_kzalloc(test, sizeof(*tw), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, tw);
	dcp = &tw->dcp;
	INIT_WORK(&dcp->hib_restore_work, dcp_hib_restore_test_work_fn);
	dcp->hib_nb.notifier_call = dcp_hib_pm_notify;

	WRITE_ONCE(dcp_hib_in_progress, false);
	KUNIT_EXPECT_EQ(test,
			dcp_hib_global_notify(&dcp_hib_global_nb,
					      PM_RESTORE_PREPARE, NULL),
			NOTIFY_DONE);
	KUNIT_EXPECT_TRUE(test, dcp_hibernating());

	/* Queue restore work and confirm PM_RESTORE_PREPARE flushes it. */
	KUNIT_ASSERT_TRUE(test, queue_work(system_long_wq, &dcp->hib_restore_work));
	KUNIT_EXPECT_EQ(test,
			dcp_hib_pm_notify(&dcp->hib_nb, PM_RESTORE_PREPARE, NULL),
			NOTIFY_DONE);
	KUNIT_EXPECT_EQ(test, atomic_read(&tw->ran), 1);
	flush_work(&dcp->hib_restore_work);

	/*
	 * Aborted restore: PM_POST_RESTORE clears dcp_hib_in_progress and
	 * replays the external link when hib_link_released was set at prepare.
	 */
	KUNIT_EXPECT_EQ(test,
			dcp_hib_global_notify(&dcp_hib_global_nb,
					      PM_POST_RESTORE, NULL),
			NOTIFY_DONE);
	KUNIT_EXPECT_FALSE(test, dcp_hibernating());

	WRITE_ONCE(dcp->hib_phase, DCP_HIB_NONE);
	dcp->hib_link_released = true;
	KUNIT_EXPECT_EQ(test,
			dcp_hib_pm_notify(&dcp->hib_nb, PM_POST_RESTORE, NULL),
			NOTIFY_DONE);
	flush_work(&dcp->hib_restore_work);
	KUNIT_EXPECT_EQ(test, atomic_read(&tw->ran), 2);

	WRITE_ONCE(dcp_hib_in_progress, prev_hib);
}

/*
 * T8103 (13.5) internal and external DCPs support cold hibernation restart
 * without a desktop_state allocation, and freeze must hold their PMGR power
 * domains up (wakeup_path) so genpd_suspend_noirq() does not power-gate
 * disp0_cpu0/dispext_cpu0 out from under the running firmware and locked
 * T8020 display DARTs.
 */
static void dcp_hib_test_noop_work(struct work_struct *work)
{
}

static void dcp_hib_13_5_test_hws(struct kunit *test,
				  const struct apple_dcp_hw_data *const *hws,
				  size_t count)
{
	u32 dummy_shmem;
	unsigned int i;

	for (i = 0; i < count; i++) {
		struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, hws[i]);
		struct apple_dcp *dcp = ctx->dcp;
		struct device *dev = dcp->dev;

		dcp->fw_compat = DCP_FIRMWARE_V_13_5;
		dcp->coproc_reg = (void __iomem *)ctx->coproc_regs;
		dcp->rtk = (struct apple_rtkit *)0x1;
		dcp->shmem = &dummy_shmem;
		dcp->hib_rx_held = true;
		dev_set_drvdata(dev, dcp);
		INIT_DELAYED_WORK(&dcp->backlight.fade_work, dcp_hib_test_noop_work);
		INIT_DELAYED_WORK(&dcp->brightness.fade_work, dcp_hib_test_noop_work);
		INIT_DELAYED_WORK(&dcp->backlight.retry_work, dcp_hib_test_noop_work);
		INIT_DELAYED_WORK(&dcp->swap_watchdog_wq, dcp_swap_watchdog);

		KUNIT_EXPECT_TRUE(test, dcp_hib_is_13_5(dcp));
		KUNIT_EXPECT_EQ(test, dcp_hib_is_ext(dcp), i == 1);
		KUNIT_EXPECT_TRUE(test, dcp_hib_can_restart(dcp));

		/* Without shmem, restart capability is false. */
		dcp->shmem = NULL;
		KUNIT_EXPECT_FALSE(test, dcp_hib_can_restart(dcp));
		dcp->shmem = &dummy_shmem;

		/*
		 * Freeze marks wakeup_path when s2r_disp_dart_with_dcp && !crashed,
		 * skips it when crashed or when !s2r_disp_dart_with_dcp, and
		 * .poweroff never marks wakeup_path.
		 */
		dcp->hib_typec_disabled = true;
		dev->power.wakeup_path = false;
		KUNIT_EXPECT_EQ(test, dcp_platform_freeze(dev), 0);
		KUNIT_EXPECT_TRUE(test, device_may_wakeup(dev) ||
				  dev->power.wakeup_path);

		dev->power.wakeup_path = false;
		WRITE_ONCE(dcp->crashed, true);
		KUNIT_EXPECT_EQ(test, dcp_platform_freeze(dev), 0);
		KUNIT_EXPECT_FALSE(test, dev->power.wakeup_path);
		WRITE_ONCE(dcp->crashed, false);

		dev->power.wakeup_path = false;
		dcp->hw.s2r_disp_dart_with_dcp = false;
		KUNIT_EXPECT_EQ(test, dcp_platform_freeze(dev), 0);
		KUNIT_EXPECT_FALSE(test, dev->power.wakeup_path);
		dcp->hw.s2r_disp_dart_with_dcp = true;

		dev->power.wakeup_path = false;
		KUNIT_EXPECT_EQ(test, dcp_platform_poweroff(dev), 0);
		KUNIT_EXPECT_TRUE(test, dcp->hib_poweroff_entered);
		KUNIT_EXPECT_FALSE(test, dev->power.wakeup_path);
		dcp->hib_poweroff_entered = false;

		/*
		 * Quiescing a 13.5 DCP (desktop == NULL) must clear the live
		 * session state, pipe_off flags, channel depths, and (for a
		 * non-external DCP such as J274 HDMI) any live AV endpoint
		 * before dcp_hib_start_13_5() calls avep_init() again.
		 */
		{
			struct apple_dcp_afkep *avep = NULL;

			if (i == 0) {
				avep = kunit_kzalloc(test, sizeof(*avep), GFP_KERNEL);
				KUNIT_ASSERT_NOT_NULL(test, avep);
				afk_ep_init_state(avep);
				dcp->avep = avep;
			}
			WRITE_ONCE(dcp->active, true);
			WRITE_ONCE(dcp->mode_state.valid, true);
			WRITE_ONCE(dcp->pipe_off, true);
			WRITE_ONCE(dcp->pipe_off_since_start, true);
			dcp->ch_cmd.depth = 1;
			dcp->ch_cb.depth = 1;
			dcp_hib_quiesce(dcp);
			if (avep) {
				KUNIT_EXPECT_TRUE(test, avep->stopping);
				KUNIT_EXPECT_NULL(test, dcp->avep);
			}
		}
		KUNIT_EXPECT_EQ(test, READ_ONCE(dcp->hib_phase), DCP_HIB_QUIESCED);
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->active));
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->mode_state.valid));
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->pipe_off));
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->pipe_off_since_start));
		KUNIT_EXPECT_EQ(test, dcp->ch_cmd.depth, 0);
		KUNIT_EXPECT_EQ(test, dcp->ch_cb.depth, 0);
	}
}

static void dcp_hib_t8103_13_5_can_restart_and_freeze(struct kunit *test)
{
	static const struct apple_dcp_hw_data *const hws[] = {
		&apple_dcp_hw_t8103,
		&apple_dcp_hw_t8103_dcpext,
	};

	dcp_hib_13_5_test_hws(test, hws, ARRAY_SIZE(hws));
}

static void dcp_hib_t8112_13_5_can_restart_and_freeze(struct kunit *test)
{
	static const struct apple_dcp_hw_data *const hws[] = {
		&apple_dcp_hw_t8112,
		&apple_dcp_hw_t8112_dcpext,
	};

	dcp_hib_13_5_test_hws(test, hws, ARRAY_SIZE(hws));
}

#define DCP_HIB_PIODMA_TEST_SLOTS	4

struct dcp_hib_piodma_test_dom {
	struct iommu_domain domain;
	unsigned long iova[DCP_HIB_PIODMA_TEST_SLOTS];
	size_t size[DCP_HIB_PIODMA_TEST_SLOTS];
	bool used[DCP_HIB_PIODMA_TEST_SLOTS];
	bool fail_unmap;
	unsigned int unmap_calls;
};

static int dcp_hib_piodma_test_map_pages(struct iommu_domain *domain,
					 unsigned long iova, phys_addr_t paddr,
					 size_t pgsize, size_t pgcount,
					 int prot, gfp_t gfp, size_t *mapped)
{
	struct dcp_hib_piodma_test_dom *dom =
		container_of(domain, struct dcp_hib_piodma_test_dom, domain);
	size_t len = pgsize * pgcount;
	unsigned int i;
	int free_slot = -1;

	for (i = 0; i < DCP_HIB_PIODMA_TEST_SLOTS; i++) {
		if (!dom->used[i]) {
			if (free_slot < 0)
				free_slot = i;
			continue;
		}
		if (iova < dom->iova[i] + dom->size[i] &&
		    dom->iova[i] < iova + len)
			return -EEXIST;
	}
	if (free_slot < 0)
		return -ENOMEM;

	dom->used[free_slot] = true;
	dom->iova[free_slot] = iova;
	dom->size[free_slot] = len;
	*mapped = len;
	return 0;
}

static size_t dcp_hib_piodma_test_unmap_pages(struct iommu_domain *domain,
					      unsigned long iova, size_t pgsize,
					      size_t pgcount,
					      struct iommu_iotlb_gather *gather)
{
	struct dcp_hib_piodma_test_dom *dom =
		container_of(domain, struct dcp_hib_piodma_test_dom, domain);
	size_t len = pgsize * pgcount;
	unsigned int i;

	dom->unmap_calls++;
	if (dom->fail_unmap)
		return 0;
	for (i = 0; i < DCP_HIB_PIODMA_TEST_SLOTS; i++) {
		if (dom->used[i] && dom->iova[i] == iova && dom->size[i] == len) {
			dom->used[i] = false;
			return len;
		}
	}
	return 0;
}

static const struct iommu_domain_ops dcp_hib_piodma_test_ops = {
	.map_pages = dcp_hib_piodma_test_map_pages,
	.unmap_pages = dcp_hib_piodma_test_unmap_pages,
};

static void dcp_hib_release_memdescs_unmaps_piodma(struct kunit *test)
{
	const unsigned int order = get_order(SZ_16K);
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, &apple_dcp_hw_t8103);
	struct apple_dcp *dcp = ctx->dcp;
	struct dcp_hib_piodma_test_dom *dom;
	struct page *page;
	struct sg_table sgt = {};
	unsigned int cycle, id;

	dom = kunit_kzalloc(test, sizeof(*dom), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, dom);
	page = alloc_pages(GFP_KERNEL | __GFP_ZERO, order);
	KUNIT_ASSERT_NOT_NULL(test, page);
	if (sg_alloc_table(&sgt, 1, GFP_KERNEL)) {
		__free_pages(page, order);
		KUNIT_FAIL_AND_ABORT(test, "sg_alloc_table failed");
	}
	sg_set_page(sgt.sgl, page, SZ_16K, 0);

	dom->domain.type = IOMMU_DOMAIN_UNMANAGED;
	dom->domain.pgsize_bitmap = SZ_16K;
	dom->domain.ops = &dcp_hib_piodma_test_ops;
	dcp->iommu_dom = &dom->domain;
	set_bit(0, dcp->memdesc_map);

	/*
	 * Across repeated cold hibernation restarts, releasing old session
	 * memdescs must unmap every piodma translation so the next session can
	 * map the same IOVAs again without hitting -EEXIST.
	 */
	for (cycle = 0; cycle < 4; cycle++) {
		for (id = 1; id <= DCP_HIB_PIODMA_TEST_SLOTS; id++) {
			dma_addr_t dva = 0xfbd40000 + (id - 1) * SZ_16K;
			ssize_t mapped;

			mapped = iommu_map_sgtable(dcp->iommu_dom, dva, &sgt,
						   IOMMU_READ | IOMMU_WRITE);
			KUNIT_ASSERT_EQ(test, mapped, (ssize_t)SZ_16K);
			set_bit(id, dcp->memdesc_map);
			dcp->memdesc[id].dva = dva;
			dcp->memdesc[id].size = SZ_16K;
			dcp->memdesc[id].piodma_mapped = true;
		}

		dcp_hib_release_memdescs(dcp);

		for (id = 1; id <= DCP_HIB_PIODMA_TEST_SLOTS; id++) {
			KUNIT_EXPECT_FALSE(test, test_bit(id, dcp->memdesc_map));
			KUNIT_EXPECT_FALSE(test, dcp->memdesc[id].piodma_mapped);
			KUNIT_EXPECT_EQ(test, dcp->memdesc[id].dva, (dma_addr_t)0);
			KUNIT_EXPECT_EQ(test, dcp->memdesc[id].size, (size_t)0);
			KUNIT_EXPECT_FALSE(test, dom->used[id - 1]);
		}
	}
	KUNIT_EXPECT_EQ(test, dom->unmap_calls, 4U * DCP_HIB_PIODMA_TEST_SLOTS);

	/* A failed piodma unmap keeps the descriptor pinned rather than freeing it. */
	KUNIT_ASSERT_EQ(test, iommu_map_sgtable(dcp->iommu_dom, 0xfbd40000, &sgt,
						IOMMU_READ | IOMMU_WRITE),
			(ssize_t)SZ_16K);
	set_bit(1, dcp->memdesc_map);
	dcp->memdesc[1].dva = 0xfbd40000;
	dcp->memdesc[1].size = SZ_16K;
	dcp->memdesc[1].piodma_mapped = true;

	dom->fail_unmap = true;
	dcp_hib_release_memdescs(dcp);
	KUNIT_EXPECT_TRUE(test, test_bit(1, dcp->memdesc_map));
	KUNIT_EXPECT_TRUE(test, dcp->memdesc[1].piodma_mapped);

	dom->fail_unmap = false;
	dcp_hib_release_memdescs(dcp);
	KUNIT_EXPECT_FALSE(test, test_bit(1, dcp->memdesc_map));
	KUNIT_EXPECT_FALSE(test, dcp->memdesc[1].piodma_mapped);
	KUNIT_EXPECT_FALSE(test, dom->used[0]);

	sg_free_table(&sgt);
	__free_pages(page, order);
}
#endif

static int dcp_s2r_test_13_5_dpms_a500(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	ctx->a500_calls++;
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_13_5_A500);
	return 0;
}

static int dcp_s2r_test_13_5_dpms_idle(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	ctx->idle_calls++;
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_13_5_IDLE);
	return ctx->idle_ret;
}

static void dcp_s2r_test_13_5_dpms_mailbox_off(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	ctx->mailbox_off_calls++;
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_MAILBOX_OFF);
}

static int dcp_s2r_test_13_5_dpms_streams(struct device *dev, u32 streams,
					  bool on, bool flush)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_EQ(test, flush, !on);
	if (dev == &ctx->dcp_dart) {
		ctx->dcp_streams = streams;
		dcp_s2r_test_push(ctx, on ? DCP_S2R_TEST_DCP_STREAMS_ON :
					    DCP_S2R_TEST_DCP_STREAMS_OFF);
	} else {
		KUNIT_EXPECT_PTR_EQ(test, dev, &ctx->disp_dart);
		ctx->disp_streams = streams;
		dcp_s2r_test_push(ctx, on ? DCP_S2R_TEST_DISP_STREAMS_ON :
					    DCP_S2R_TEST_DISP_STREAMS_OFF);
	}
	return ctx->streams_ret;
}

static void dcp_s2r_test_noop_work(struct work_struct *work)
{
}

struct dcp_s2r_test_saved_state {
	enum system_states sys_state;
#ifdef CONFIG_SUSPEND
	suspend_state_t suspend_target;
#endif
};

static void dcp_s2r_test_restore_state(void *data)
{
	struct dcp_s2r_test_saved_state *saved = data;

	system_state = saved->sys_state;
#ifdef CONFIG_SUSPEND
	pm_suspend_target_state = saved->suspend_target;
#endif
}

static struct dcp_s2r_test_ctx *dcp_s2r_t8103_13_5_dpms_setup(struct kunit *test,
							      u32 *dummy_shmem)
{
	struct dcp_s2r_test_saved_state *saved;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, &apple_dcp_hw_t8103);
	struct apple_dcp *dcp = ctx->dcp;

	saved = kunit_kzalloc(test, sizeof(*saved), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, saved);
	saved->sys_state = system_state;
#ifdef CONFIG_SUSPEND
	saved->suspend_target = pm_suspend_target_state;
#endif
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test, dcp_s2r_test_restore_state,
							saved), 0);
	system_state = SYSTEM_RUNNING;
#ifdef CONFIG_SUSPEND
	pm_suspend_target_state = PM_SUSPEND_ON;
#endif

	dcp->fw_compat = DCP_FIRMWARE_V_13_5;
	dcp->panel.width_mm = 286;
	dcp->coproc_reg = (void __iomem *)ctx->coproc_regs;
	dcp->shmem = dummy_shmem;
	ctx->coproc_regs[APPLE_DCP_COPROC_CPU_CONTROL / sizeof(u32)] =
		APPLE_DCP_COPROC_CPU_CONTROL_RUN;
	mutex_init(&dcp->s2r_prewarm_lock);
	spin_lock_init(&dcp->hdr.lock);
	INIT_WORK(&dcp->s2r_prewarm_work, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->s2r_prewarm_off_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->dpms_ext_wq, dcp_s2r_test_noop_work);
	dev_set_drvdata(dcp->dev, dcp);

	kunit_activate_static_stub(test, dcp_s2r_find_darts, dcp_s2r_test_find_darts);
	kunit_activate_static_stub(test, dcp_s2r_put_darts, dcp_s2r_test_put_darts);
	kunit_activate_static_stub(test, dcp_s2r_13_5_a500, dcp_s2r_test_13_5_dpms_a500);
	kunit_activate_static_stub(test, dcp_13_5_rtkit_idle, dcp_s2r_test_13_5_dpms_idle);
	kunit_activate_static_stub(test, dcp_s2r_idle_undo, dcp_s2r_test_idle_undo);
	kunit_activate_static_stub(test, dcp_s2r_mailbox_off, dcp_s2r_test_13_5_dpms_mailbox_off);
	kunit_activate_static_stub(test, dcp_s2r_dart_display_streams,
				   dcp_s2r_test_13_5_dpms_streams);
	kunit_activate_static_stub(test, dcp_s2r_domains_off, dcp_s2r_test_domains_off);
	kunit_activate_static_stub(test, dcp_s2r_13_5_t8103_rtkit_wake,
				   dcp_s2r_test_t8103_13_5_rtkit_wake);
	kunit_activate_static_stub(test, dcp_s2r_rtkit_crashed, dcp_s2r_test_rtkit_crashed);
	return ctx;
}

/*
 * Only internal T8103 panels on 13.5 firmware with apple,display-power
 * (hw.s2r) opt into DPMS/s2idle power-gating; desktop HDMI outputs,
 * external DCPs, and non-13.5 firmware are excluded.
 */
static void dcp_s2r_t8103_13_5_dpms_capable(struct kunit *test)
{
	u32 dummy_shmem = 0;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8103_13_5_dpms_setup(test, &dummy_shmem);
	struct apple_dcp *dcp = ctx->dcp;

	KUNIT_EXPECT_TRUE(test, dcp_13_5_dpms_capable(dcp));

#ifdef CONFIG_SUSPEND
	pm_suspend_target_state = PM_SUSPEND_ON;
	KUNIT_EXPECT_TRUE(test, dcp_dpms_power_cycles(dcp));
	pm_suspend_target_state = PM_SUSPEND_TO_IDLE;
	KUNIT_EXPECT_TRUE(test, dcp_dpms_power_cycles(dcp));
	pm_suspend_target_state = PM_SUSPEND_ON;
#endif

	/* Fixed-HDMI desktop T8103 (no panel / primary external) is excluded. */
	dcp->fixed_connector_type = DRM_MODE_CONNECTOR_HDMIA;
	KUNIT_EXPECT_FALSE(test, dcp_13_5_dpms_capable(dcp));
	dcp->fixed_connector_type = DRM_MODE_CONNECTOR_eDP;

	dcp->panel.width_mm = 0;
	KUNIT_EXPECT_FALSE(test, dcp_13_5_dpms_capable(dcp));
	dcp->panel.width_mm = 286;

	/* Missing apple,display-power (cleared at probe) disables DPMS gating. */
	dcp->hw.s2r = false;
	KUNIT_EXPECT_FALSE(test, dcp_13_5_dpms_capable(dcp));
	dcp->hw.s2r = true;

	/* Non-13.5 firmware uses dcp_s2r_capable() instead. */
	dcp->fw_compat = DCP_FIRMWARE_V_27_0;
	KUNIT_EXPECT_FALSE(test, dcp_13_5_dpms_capable(dcp));
	dcp->fw_compat = DCP_FIRMWARE_V_13_5;

	/* External T8103 DCPExt uses runtime ext_idle, not panel DPMS. */
	dcp->hw = apple_dcp_hw_t8103_dcpext;
	KUNIT_EXPECT_FALSE(test, dcp_13_5_dpms_capable(dcp));
}

/*
 * T8103 13.5 DPMS off must run A500 -> idle -> mailbox off -> clear RUN ->
 * stop display/DCP DART streams -> domains off, and DPMS on must run
 * domains on -> wake DCP/display DART streams -> retaining-context RTKit wake,
 * cleanly across repeated cycles.
 */
static void dcp_s2r_t8103_13_5_dpms_off_on_order(struct kunit *test)
{
	u32 dummy_shmem = 0;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8103_13_5_dpms_setup(test, &dummy_shmem);
	struct apple_dcp *dcp = ctx->dcp;
	unsigned int cycle;

	for (cycle = 0; cycle < 2; cycle++) {
		ctx->nops = 0;
		ctx->put_darts_calls = 0;
		ctx->coproc_regs[APPLE_DCP_COPROC_CPU_CONTROL / sizeof(u32)] =
			APPLE_DCP_COPROC_CPU_CONTROL_RUN;

		KUNIT_ASSERT_TRUE(test, dcp_dpms_power_off(dcp));
		KUNIT_EXPECT_TRUE(test, dcp->dpms_powered_off);
		KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->crashed));
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->sleep_cold_stopped));
		KUNIT_EXPECT_EQ(test,
				ctx->coproc_regs[APPLE_DCP_COPROC_CPU_CONTROL / sizeof(u32)] &
				APPLE_DCP_COPROC_CPU_CONTROL_RUN, 0U);
		KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 1U);
		KUNIT_ASSERT_EQ(test, ctx->nops, 6U);
		KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_13_5_A500);
		KUNIT_EXPECT_EQ(test, ctx->ops[1], DCP_S2R_TEST_13_5_IDLE);
		KUNIT_EXPECT_EQ(test, ctx->ops[2], DCP_S2R_TEST_MAILBOX_OFF);
		KUNIT_EXPECT_EQ(test, ctx->ops[3], DCP_S2R_TEST_DISP_STREAMS_OFF);
		KUNIT_EXPECT_EQ(test, ctx->ops[4], DCP_S2R_TEST_DCP_STREAMS_OFF);
		KUNIT_EXPECT_EQ(test, ctx->ops[5], DCP_S2R_TEST_DOMAINS_OFF);
		KUNIT_EXPECT_EQ(test, ctx->disp_streams, dcp_s2r_t8103.disp_streams);
		KUNIT_EXPECT_EQ(test, ctx->dcp_streams, dcp_s2r_t8103.dcp_streams);

		ctx->nops = 0;
		ctx->put_darts_calls = 0;
		ctx->domains_on_saw_up = true;

		KUNIT_ASSERT_TRUE(test, dcp_dpms_power_on(dcp));
		KUNIT_EXPECT_FALSE(test, dcp->dpms_powered_off);
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->s2r_fw_down));
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->crashed));
		KUNIT_EXPECT_FALSE(test, ctx->domains_on_saw_up);
		KUNIT_EXPECT_TRUE(test, dcp->s2r_domains_up);
		KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 1U);
		KUNIT_ASSERT_EQ(test, ctx->nops, 4U);
		KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_DOMAINS_ON);
		KUNIT_EXPECT_EQ(test, ctx->ops[1], DCP_S2R_TEST_DCP_STREAMS_ON);
		KUNIT_EXPECT_EQ(test, ctx->ops[2], DCP_S2R_TEST_DISP_STREAMS_ON);
		KUNIT_EXPECT_EQ(test, ctx->ops[3], DCP_S2R_TEST_T8103_13_5_RTKIT_WAKE);
	}
}

/*
 * Refused idle or missing DCP DART during T8103 13.5 DPMS off must unwind
 * cleanly and leave the firmware running (pipe-off fallback) with no crash.
 */
static void dcp_s2r_t8103_13_5_dpms_off_unwind(struct kunit *test)
{
	u32 dummy_shmem = 0;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8103_13_5_dpms_setup(test, &dummy_shmem);
	struct apple_dcp *dcp = ctx->dcp;

	/* Missing DCP DART aborts before A500 or RTKit idle. */
	ctx->find_darts_missing_dcp = true;
	KUNIT_EXPECT_FALSE(test, dcp_dpms_power_off(dcp));
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
	KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 1U);
	KUNIT_EXPECT_FALSE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->s2r_fw_down));
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->crashed));

	/* Refused RTKit idle undoes AP power and keeps RUN set. */
	ctx->find_darts_missing_dcp = false;
	ctx->put_darts_calls = 0;
	ctx->idle_ret = -EBUSY;
	KUNIT_EXPECT_FALSE(test, dcp_dpms_power_off(dcp));
	KUNIT_EXPECT_EQ(test, ctx->undo_calls, 1U);
	KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 1U);
	KUNIT_EXPECT_EQ(test, ctx->mailbox_off_calls, 0U);
	KUNIT_EXPECT_NE(test,
			ctx->coproc_regs[APPLE_DCP_COPROC_CPU_CONTROL / sizeof(u32)] &
			APPLE_DCP_COPROC_CPU_CONTROL_RUN, 0U);
	KUNIT_EXPECT_FALSE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->s2r_fw_down));
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->crashed));

	/* Refused RTKit idle when RTKit already crashed must not call idle_undo. */
	ctx->undo_calls = 0;
	ctx->rtkit_crashed = true;
	ctx->idle_ret = -ETIMEDOUT;
	KUNIT_EXPECT_FALSE(test, dcp_dpms_power_off(dcp));
	KUNIT_EXPECT_EQ(test, ctx->undo_calls, 0U);
	KUNIT_EXPECT_FALSE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->s2r_fw_down));
	ctx->rtkit_crashed = false;

	/* Reboot/shutdown suppresses DPMS power-gating cleanly. */
	ctx->idle_ret = 0;
	ctx->nops = 0;
	system_state = SYSTEM_RESTART;
	KUNIT_EXPECT_FALSE(test, dcp_dpms_power_off(dcp));
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
	KUNIT_EXPECT_FALSE(test, dcp->dpms_powered_off);
	system_state = SYSTEM_RUNNING;

	/*
	 * Partial failure after quiesce/halt (s2r_fw_down == true) must still set
	 * dpms_powered_off = true alongside crashed + sleep_cold_stopped so
	 * shutdown skips piodma/RTKit teardown over dark or uncertain DARTs.
	 */
	ctx->streams_ret = -EIO;
	KUNIT_EXPECT_TRUE(test, dcp_dpms_power_off(dcp));
	KUNIT_EXPECT_TRUE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->crashed));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->sleep_cold_stopped));
	ctx->nops = 0;
	KUNIT_EXPECT_TRUE(test, dcp_dpms_power_on(dcp));
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
	KUNIT_EXPECT_TRUE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
	system_state = SYSTEM_RESTART;
	KUNIT_EXPECT_TRUE(test, dcp_shutdown_domains_off(dcp));
	system_state = SYSTEM_RUNNING;

	/* Same invariant when dcp_s2r_domains_off() fails after stream stop. */
	dcp->dpms_powered_off = false;
	WRITE_ONCE(dcp->s2r_fw_down, false);
	WRITE_ONCE(dcp->crashed, false);
	WRITE_ONCE(dcp->sleep_cold_stopped, false);
	ctx->coproc_regs[APPLE_DCP_COPROC_CPU_CONTROL / sizeof(u32)] =
		APPLE_DCP_COPROC_CPU_CONTROL_RUN;
	ctx->streams_ret = 0;
	ctx->domains_off_ret = -EIO;
	KUNIT_EXPECT_TRUE(test, dcp_dpms_power_off(dcp));
	KUNIT_EXPECT_TRUE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->crashed));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->sleep_cold_stopped));
	/* Subsequent DPMS on must refuse to re-enter domains/DART/RTKit wake. */
	ctx->nops = 0;
	KUNIT_EXPECT_TRUE(test, dcp_dpms_power_on(dcp));
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
	KUNIT_EXPECT_TRUE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
	system_state = SYSTEM_RESTART;
	KUNIT_EXPECT_TRUE(test, dcp_shutdown_domains_off(dcp));
	system_state = SYSTEM_RUNNING;
}

/*
 * Failed T8103 13.5 RTKit wake during DPMS on must stop mailbox RX, clear RUN,
 * and latch crashed + sleep_cold_stopped without clearing s2r_fw_down.
 */
static void dcp_s2r_t8103_13_5_dpms_on_wake_fail(struct kunit *test)
{
	u32 dummy_shmem = 0;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8103_13_5_dpms_setup(test, &dummy_shmem);
	struct apple_dcp *dcp = ctx->dcp;

	KUNIT_ASSERT_TRUE(test, dcp_dpms_power_off(dcp));
	ctx->nops = 0;
	ctx->mailbox_off_calls = 0;
	ctx->rtkit_wake_ret = -ETIMEDOUT;
	ctx->coproc_regs[APPLE_DCP_COPROC_CPU_CONTROL / sizeof(u32)] =
		APPLE_DCP_COPROC_CPU_CONTROL_RUN;

	KUNIT_EXPECT_TRUE(test, dcp_dpms_power_on(dcp));
	KUNIT_EXPECT_EQ(test, ctx->mailbox_off_calls, 1U);
	KUNIT_EXPECT_EQ(test,
			ctx->coproc_regs[APPLE_DCP_COPROC_CPU_CONTROL / sizeof(u32)] &
			APPLE_DCP_COPROC_CPU_CONTROL_RUN, 0U);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->crashed));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->sleep_cold_stopped));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
	KUNIT_EXPECT_TRUE(test, dcp->dpms_powered_off);

	/* Repeated DPMS on after wake failure refuses to touch domains or RTKit. */
	ctx->nops = 0;
	KUNIT_EXPECT_TRUE(test, dcp_dpms_power_on(dcp));
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
	KUNIT_EXPECT_TRUE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
}

#ifdef CONFIG_PM_SLEEP
/*
 * System suspend/resume while a T8103 13.5 internal panel is already DPMS
 * powered off must not touch stopped firmware or DARTs; s2idle resume keeps
 * domains off without extra work. Under CONFIG_HIBERNATION, freeze refuses
 * s2r_fw_down and dcp_hib_prepare() wakes firmware before freeze.
 */
static void dcp_s2r_t8103_13_5_dpms_sleep_guards(struct kunit *test)
{
	u32 dummy_shmem = 0;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8103_13_5_dpms_setup(test, &dummy_shmem);
	struct apple_dcp *dcp = ctx->dcp;
	struct device *dev = dcp->dev;

	KUNIT_ASSERT_TRUE(test, dcp_dpms_power_off(dcp));
	ctx->nops = 0;
	ctx->put_darts_calls = 0;
	dev->power.wakeup_path = false;

	KUNIT_EXPECT_EQ(test, dcp_platform_suspend(dev), 0);
	KUNIT_EXPECT_TRUE(test, device_may_wakeup(dev) || dev->power.wakeup_path);
	KUNIT_EXPECT_FALSE(test, dcp->s2r_13_5_stopped);
	KUNIT_EXPECT_FALSE(test, dcp->sleep_fw_runs);
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);

	/* s2idle resume (!pm_resume_via_firmware): stays off without touching HW. */
	KUNIT_EXPECT_EQ(test, dcp_platform_resume(dev), 0);
	KUNIT_EXPECT_TRUE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);

	/* Deep-sleep resume (pm_resume_via_firmware): re-gates domains while DPMS stays off. */
	ctx->nops = 0;
	ctx->put_darts_calls = 0;
	pm_set_resume_via_firmware();
	KUNIT_EXPECT_EQ(test, dcp_platform_resume(dev), 0);
	pm_suspend_clear_flags();
	KUNIT_ASSERT_EQ(test, ctx->nops, 1U);
	KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_DOMAINS_OFF);
	KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 1U);
	KUNIT_EXPECT_TRUE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->crashed));
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->sleep_cold_stopped));
	ctx->nops = 0;

#ifdef CONFIG_HIBERNATION
	/* Direct freeze while firmware is down must be refused safely. */
	KUNIT_EXPECT_EQ(test, dcp_platform_freeze(dev), -EBUSY);
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);

	/* Hibernation prepare wakes firmware cleanly before freeze. */
	KUNIT_EXPECT_EQ(test, dcp_hib_prepare(dcp), 0);
	KUNIT_EXPECT_FALSE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->s2r_fw_down));
	KUNIT_ASSERT_EQ(test, ctx->nops, 4U);
	KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_DOMAINS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[3], DCP_S2R_TEST_T8103_13_5_RTKIT_WAKE);

	/* Power off again to test failed deep-sleep re-gating latch. */
	ctx->nops = 0;
	KUNIT_ASSERT_TRUE(test, dcp_dpms_power_off(dcp));
#endif

	/* Failed deep-sleep domain re-gating latches crashed + sleep_cold_stopped. */
	ctx->nops = 0;
	ctx->put_darts_calls = 0;
	ctx->domains_off_ret = -EIO;
	pm_set_resume_via_firmware();
	KUNIT_EXPECT_EQ(test, dcp_platform_resume(dev), 0);
	pm_suspend_clear_flags();
	ctx->domains_off_ret = 0;
	KUNIT_ASSERT_EQ(test, ctx->nops, 1U);
	KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_DOMAINS_OFF);
	KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 1U);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->crashed));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->sleep_cold_stopped));
	KUNIT_EXPECT_TRUE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));

	/* Later DPMS on and hibernation prepare must not run domains_on over on domains. */
	ctx->nops = 0;
	KUNIT_EXPECT_TRUE(test, dcp_dpms_power_on(dcp));
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
	KUNIT_EXPECT_TRUE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
#ifdef CONFIG_HIBERNATION
	KUNIT_EXPECT_EQ(test, dcp_hib_prepare(dcp), -EIO);
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
#endif

	/* Repeated deep-sleep resume must not re-gate once cold-stopped or crashed. */
	ctx->nops = 0;
	ctx->put_darts_calls = 0;
	pm_set_resume_via_firmware();
	KUNIT_EXPECT_EQ(test, dcp_platform_resume(dev), 0);
	pm_suspend_clear_flags();
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
	KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 0U);

	WRITE_ONCE(dcp->sleep_cold_stopped, false);
	WRITE_ONCE(dcp->crashed, true);
	ctx->nops = 0;
	ctx->put_darts_calls = 0;
	pm_set_resume_via_firmware();
	KUNIT_EXPECT_EQ(test, dcp_platform_resume(dev), 0);
	pm_suspend_clear_flags();
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
	KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 0U);

	WRITE_ONCE(dcp->sleep_cold_stopped, true);
	WRITE_ONCE(dcp->crashed, false);
	ctx->nops = 0;
	ctx->put_darts_calls = 0;
	pm_set_resume_via_firmware();
	KUNIT_EXPECT_EQ(test, dcp_platform_resume(dev), 0);
	pm_suspend_clear_flags();
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
	KUNIT_EXPECT_EQ(test, ctx->put_darts_calls, 0U);
}
#endif

static int dcp_s2r_test_retain_live_session(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	ctx->retain_session_calls++;
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_RETAIN_SESSION);
	WRITE_ONCE(dcp->retain_dma, true);
	return 0;
}

static void dcp_s2r_test_release_piodma(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_PTR_EQ(test, dcp, ctx->dcp);
	ctx->release_piodma_calls++;
	dcp_s2r_test_push(ctx, DCP_S2R_TEST_RELEASE_PIODMA);
}

static void dcp_s2r_test_release_halted_session(void *data)
{
	struct device *dev = data;
	struct dcp_session_ref *session, *next;
	LIST_HEAD(released);
	unsigned long flags;

	spin_lock_irqsave(&dcp_retained_sessions_lock, flags);
	list_for_each_entry_safe(session, next, &dcp_retained_sessions, link) {
		if (session->dev == dev)
			list_move_tail(&session->link, &released);
	}
	spin_unlock_irqrestore(&dcp_retained_sessions_lock, flags);

	list_for_each_entry_safe(session, next, &released, link) {
		list_del(&session->link);
		dcp_retain_live_session_abort(session);
	}
}

static void dcp_s2r_t8103_13_5_dpms_init_unbind_works(struct apple_dcp *dcp)
{
	device_initialize(dcp->dev);
	mutex_init(&dcp->iomfb.lock);
	mutex_init(&dcp->hpd_mutex);
	mutex_init(&dcp->tb_event_lock);
	spin_lock_init(&dcp->relink_lock);
	spin_lock_init(&dcp->backlight.lock);
	spin_lock_init(&dcp->camera_ind.lock);
	mutex_init(&dcp->fb_mirror_lock);
	xa_init(&dcp->fb_mirrors);
	INIT_WORK(&dcp->camera_ind.kick, dcp_s2r_test_noop_work);
	INIT_WORK(&dcp->camera_ind.notify, dcp_s2r_test_noop_work);
	INIT_WORK(&dcp->dimensions_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->swap_watchdog_wq, dcp_s2r_test_noop_work);
	INIT_WORK(&dcp->vblank_wq, dcp_s2r_test_noop_work);
	INIT_WORK(&dcp->external_stop_work, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->external_stop_retry_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->peer_recall_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->hdmi_converter_off_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->bl_fallback_wq, dcp_s2r_test_noop_work);
	INIT_WORK(&dcp->bl_register_wq, dcp_s2r_test_noop_work);
	INIT_WORK(&dcp->bl_update_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->backlight.fade_work, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->brightness.fade_work, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->backlight.retry_work, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->typec_reconnect_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->placeholder_edid_wq, dcp_s2r_test_noop_work);
	INIT_WORK(&dcp->t8132_port_work, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->typec_relink_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->typec_dropped_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->announce_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->hdmi_settle_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->hdmi_recheck_wq, dcp_s2r_test_noop_work);
	INIT_WORK(&dcp->hdmi_reclaim_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->link_recovery_wq, dcp_s2r_test_noop_work);
	INIT_WORK(&dcp->tb_event_work, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->hotplug_retrain_retry_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->hybrid_wq, dcp_s2r_test_noop_work);
}

/*
 * Runtime dcp_comp_unbind() while a T8103 13.5 internal panel is DPMS-off must
 * wake domains/DARTs/firmware before endpoint/piodma/RTKit teardown, retain
 * the live session via dcp_retain_live_session() if waking fails or the panel
 * already cold-stopped while dark, and leave shutdown dark unbind untouched.
 */
static void dcp_s2r_t8103_13_5_dpms_unbind(struct kunit *test)
{
	u32 dummy_shmem = 0;
	struct dcp_s2r_test_ctx *ctx;
	struct apple_dcp *dcp;

	/* 1. Runtime unbind while DPMS-off wakes cleanly before halt and piodma release. */
	ctx = dcp_s2r_t8103_13_5_dpms_setup(test, &dummy_shmem);
	dcp = ctx->dcp;
	dcp_s2r_t8103_13_5_dpms_init_unbind_works(dcp);
	KUNIT_ASSERT_EQ(test,
			kunit_add_action_or_reset(test, dcp_s2r_test_release_halted_session,
						  dcp->dev),
			0);
	kunit_activate_static_stub(test, dcp_retain_live_session,
				   dcp_s2r_test_retain_live_session);
	kunit_activate_static_stub(test, dcp_release_piodma_iommu_dev,
				   dcp_s2r_test_release_piodma);

	KUNIT_ASSERT_TRUE(test, dcp_dpms_power_off(dcp));
	dcp->shmem = NULL;
	ctx->nops = 0;
	ctx->retain_session_calls = 0;
	ctx->release_piodma_calls = 0;

	dcp_comp_unbind(dcp->dev, NULL, NULL);

	KUNIT_EXPECT_FALSE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->retain_dma));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
	KUNIT_EXPECT_TRUE(test, dcp_session_retained(dcp->dev));
	KUNIT_EXPECT_EQ(test, ctx->retain_session_calls, 0U);
	KUNIT_EXPECT_EQ(test, ctx->release_piodma_calls, 1U);
	KUNIT_ASSERT_EQ(test, ctx->nops, 7U);
	KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_DOMAINS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[1], DCP_S2R_TEST_DCP_STREAMS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[2], DCP_S2R_TEST_DISP_STREAMS_ON);
	KUNIT_EXPECT_EQ(test, ctx->ops[3], DCP_S2R_TEST_T8103_13_5_RTKIT_WAKE);
	KUNIT_EXPECT_EQ(test, ctx->ops[4], DCP_S2R_TEST_13_5_IDLE);
	KUNIT_EXPECT_EQ(test, ctx->ops[5], DCP_S2R_TEST_MAILBOX_OFF);
	KUNIT_EXPECT_EQ(test, ctx->ops[6], DCP_S2R_TEST_RELEASE_PIODMA);

	/* 2. Failed wake inside dcp_comp_unbind() retains live session and skips piodma. */
	ctx = dcp_s2r_t8103_13_5_dpms_setup(test, &dummy_shmem);
	dcp = ctx->dcp;
	dcp_s2r_t8103_13_5_dpms_init_unbind_works(dcp);
	KUNIT_ASSERT_TRUE(test, dcp_dpms_power_off(dcp));
	dcp->shmem = NULL;
	ctx->nops = 0;
	ctx->retain_session_calls = 0;
	ctx->release_piodma_calls = 0;
	ctx->rtkit_wake_ret = -ETIMEDOUT;

	dcp_comp_unbind(dcp->dev, NULL, NULL);

	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->retain_dma));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->crashed));
	KUNIT_EXPECT_EQ(test, ctx->retain_session_calls, 1U);
	KUNIT_EXPECT_EQ(test, ctx->release_piodma_calls, 0U);

	/* 3. Partial DPMS-off failure (crashed + cold-stopped) retains without wake attempt. */
	ctx = dcp_s2r_t8103_13_5_dpms_setup(test, &dummy_shmem);
	dcp = ctx->dcp;
	dcp_s2r_t8103_13_5_dpms_init_unbind_works(dcp);
	ctx->domains_off_ret = -EIO;
	KUNIT_ASSERT_TRUE(test, dcp_dpms_power_off(dcp));
	dcp->shmem = NULL;
	ctx->nops = 0;
	ctx->retain_session_calls = 0;
	ctx->release_piodma_calls = 0;

	dcp_comp_unbind(dcp->dev, NULL, NULL);

	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->retain_dma));
	KUNIT_EXPECT_EQ(test, ctx->retain_session_calls, 1U);
	KUNIT_EXPECT_EQ(test, ctx->release_piodma_calls, 0U);
	KUNIT_ASSERT_EQ(test, ctx->nops, 1U);
	KUNIT_EXPECT_EQ(test, ctx->ops[0], DCP_S2R_TEST_RETAIN_SESSION);

	/* 4. Shutdown unbind while DPMS-off skips wake, retain, and piodma teardown. */
	ctx = dcp_s2r_t8103_13_5_dpms_setup(test, &dummy_shmem);
	dcp = ctx->dcp;
	dcp_s2r_t8103_13_5_dpms_init_unbind_works(dcp);
	KUNIT_ASSERT_TRUE(test, dcp_dpms_power_off(dcp));
	dcp->shmem = NULL;
	ctx->nops = 0;
	ctx->retain_session_calls = 0;
	ctx->release_piodma_calls = 0;
	system_state = SYSTEM_RESTART;

	dcp_comp_unbind(dcp->dev, NULL, NULL);

	system_state = SYSTEM_RUNNING;
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->retain_dma));
	KUNIT_EXPECT_TRUE(test, dcp->dpms_powered_off);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->s2r_fw_down));
	KUNIT_EXPECT_EQ(test, ctx->retain_session_calls, 0U);
	KUNIT_EXPECT_EQ(test, ctx->release_piodma_calls, 0U);
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
}

struct dcp_s2r_dpms_v27_ctx {
	unsigned int poweroffs;
	unsigned int powerons;
	unsigned int dptx_connects;
	bool complete_hpd_on_connect;
};

static bool dcp_s2r_v27_poweroff_stub(struct apple_dcp *dcp, bool pipe_unplugged)
{
	struct kunit *test = kunit_get_current_test();
	struct dcp_s2r_dpms_v27_ctx *dpms = test->priv;

	dpms->poweroffs++;
	return true;
}

static void dcp_s2r_v27_poweron_stub(struct apple_dcp *dcp)
{
	struct kunit *test = kunit_get_current_test();
	struct dcp_s2r_dpms_v27_ctx *dpms = test->priv;

	dpms->powerons++;
}

static int dcp_s2r_v27_dptx_connect_stub(struct apple_dcp *dcp, u32 port)
{
	struct kunit *test = kunit_get_current_test();
	struct dcp_s2r_dpms_v27_ctx *dpms = test->priv;

	dpms->dptx_connects++;
	if (dpms->complete_hpd_on_connect)
		complete_all(&dcp->typec_iomfb_hpd_ready);
	return 0;
}

/*
 * Firmware 27 direct Type-C DPMS off keeps DPTX connected, so it must still
 * mark typec_crtc_off = true for standby HPD-bounce suppression. On wake,
 * dcp_poweron() must not wait for a fresh IOMFB hotplug while DPTX stayed
 * connected, and must still wait when DPTX was withdrawn (e.g. after S2R).
 */
static void dcp_s2r_t8142_dcpext_dpms_off_on(struct kunit *test)
{
	struct dcp_s2r_dpms_v27_ctx dpms = {};
	struct platform_device *pdev;
	struct apple_dcp *dcp;
	unsigned long start;

	pdev = kunit_platform_device_alloc(test, "dcp-v27-dpms", PLATFORM_DEVID_AUTO);
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, pdev);
	KUNIT_ASSERT_EQ(test, kunit_platform_device_add(test, pdev), 0);

	dcp = kunit_kzalloc(test, sizeof(*dcp), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, dcp);
	platform_set_drvdata(pdev, dcp);
	dcp->dev = &pdev->dev;
	dcp->hw = apple_dcp_hw_t8142_dcpext;
	dcp->fw_compat = DCP_FIRMWARE_V_27_0;
	dcp->fixed_connector_type = DRM_MODE_CONNECTOR_USB;
	dcp->typec_cable_connected = true;
	dcp->dptxport[0].connected = true;
	mutex_init(&dcp->hpd_mutex);
	mutex_init(&dcp->iomfb.lock);
	spin_lock_init(&dcp->relink_lock);
	init_completion(&dcp->typec_iomfb_hpd_ready);
	INIT_DELAYED_WORK(&dcp->swap_watchdog_wq, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->typec_reconnect_wq, dcp_s2r_test_noop_work);

	test->priv = &dpms;
	kunit_activate_static_stub(test, _dcp_poweroff, dcp_s2r_v27_poweroff_stub);
	kunit_activate_static_stub(test, _dcp_poweron, dcp_s2r_v27_poweron_stub);
	kunit_activate_static_stub(test, dcp_dptx_connect, dcp_s2r_v27_dptx_connect_stub);

	/* 1. DPMS off marks typec_crtc_off while keeping DPTX connected. */
	KUNIT_EXPECT_TRUE(test, dcp_crtc_poweroff(pdev));
	KUNIT_EXPECT_EQ(test, dpms.poweroffs, 1U);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->typec_crtc_off));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->dptxport[0].connected));
	KUNIT_EXPECT_FALSE(test, completion_done(&dcp->typec_iomfb_hpd_ready));

	/* 2. DPMS wake with DPTX still connected must not stall on hpd_ready. */
	start = jiffies;
	KUNIT_EXPECT_EQ(test, dcp_poweron(pdev), 0);
	KUNIT_EXPECT_LT(test, jiffies_to_msecs(jiffies - start), 1000U);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->typec_crtc_off));
	KUNIT_EXPECT_EQ(test, dpms.dptx_connects, 1U);
	KUNIT_EXPECT_EQ(test, dpms.powerons, 1U);
	KUNIT_EXPECT_FALSE(test, completion_done(&dcp->typec_iomfb_hpd_ready));

	/* 3. Wake after S2R (DPTX withdrawn) still waits for hpd_ready. */
	WRITE_ONCE(dcp->typec_crtc_off, true);
	WRITE_ONCE(dcp->dptxport[0].connected, false);
	reinit_completion(&dcp->typec_iomfb_hpd_ready);
	dpms.complete_hpd_on_connect = true;
	KUNIT_EXPECT_EQ(test, dcp_poweron(pdev), 0);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->typec_crtc_off));
	KUNIT_EXPECT_TRUE(test, completion_done(&dcp->typec_iomfb_hpd_ready));
	KUNIT_EXPECT_EQ(test, dpms.dptx_connects, 2U);
	KUNIT_EXPECT_EQ(test, dpms.powerons, 2U);
}

#if IS_ENABLED(CONFIG_GPIOLIB) && defined(CONFIG_SUSPEND)
static int dcp_s2r_test_line_direction(struct gpio_chip *gc, unsigned int line)
{
	return line == DCP_S2R_TEST_HDMI_HPD ? GPIO_LINE_DIRECTION_IN : GPIO_LINE_DIRECTION_OUT;
}

static int dcp_s2r_test_line_get(struct gpio_chip *gc, unsigned int line)
{
	struct dcp_s2r_test_ctx *ctx = gpiochip_get_data(gc);

	return ctx->hdmi_lines[line];
}

static int dcp_s2r_test_line_set(struct gpio_chip *gc, unsigned int line, int value)
{
	struct dcp_s2r_test_ctx *ctx = gpiochip_get_data(gc);

	if (line == DCP_S2R_TEST_HDMI_CONVERTER && value != ctx->hdmi_lines[line]) {
		if (value)
			ctx->hdmi_converter_off_us =
				ktime_us_delta(ktime_get(), ctx->hdmi_converter_down);
		else
			ctx->hdmi_converter_down = ktime_get();
	}
	/* Only who sets the output up sets this one. */
	if (line == DCP_S2R_TEST_HDMI_5V)
		ctx->hdmi_setups++;
	ctx->hdmi_lines[line] = value;
	return 0;
}

static void dcp_s2r_test_line_free(void *desc)
{
	gpiochip_free_own_desc(desc);
}

static struct gpio_desc *dcp_s2r_test_line(struct kunit *test, struct gpio_chip *gc,
					   enum dcp_s2r_test_hdmi_line line,
					   enum gpiod_flags flags)
{
	struct gpio_desc *desc = gpiochip_request_own_desc(gc, line, "dcp-s2r-test",
							   GPIO_ACTIVE_HIGH, flags);

	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, desc);
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test, dcp_s2r_test_line_free, desc), 0);
	return desc;
}

/* Both DARTs are dark from before the stop is handed over until the resume. */
static int dcp_s2r_test_t8152_dark(struct device *dev, bool dark)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);
	bool *state = dev == &ctx->dcp_dart ? &ctx->dcp_dark : &ctx->disp_dark;

	if (dark && dev == ctx->dark_fails)
		return -EBUSY;
	*state = dark;
	return 0;
}

/* The AP link's release can't be taken back, so it is no part of the suspend. */
static int dcp_s2r_test_t8152_release(struct apple_dcp *dcp)
{
	KUNIT_FAIL(kunit_get_current_test(), "AP link released before the commit");
	return 0;
}

static struct dcp_s2r_test_ctx *dcp_s2r_test_ctx_of(struct apple_dcp *dcp)
{
	return container_of(dcp->dev, struct dcp_s2r_test_ctx, dev);
}

/* The suspend asks for this twice: around the release of the link. */
static void dcp_s2r_test_t8152_settle(struct apple_dcp *dcp, ktime_t deadline, const char *when)
{
	if (!strcmp(when, "after the withdrawal"))
		dcp->dptxport[0].connected = false;
}

/* The link work on its worker, held back until a test has seen what the resume itself did */
static void dcp_s2r_test_link_work(struct work_struct *work)
{
	struct apple_dcp *dcp = container_of(work, struct apple_dcp, ext_link_work);
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_ctx_of(dcp);

	current->kunit_test = ctx->test;
	wait_for_completion(&ctx->link_go);
	ctx->links++;
	dcp_ext_link_work(work);
	current->kunit_test = NULL;
}

static void dcp_s2r_test_link_release(struct work_struct *work)
{
	complete(&container_of(to_delayed_work(work), struct dcp_s2r_test_ctx,
			       link_release)->link_go);
}

/* The link work has been queued for the @n-th time: let it run. */
static void dcp_s2r_test_link(struct kunit *test, struct dcp_s2r_test_ctx *ctx, unsigned int n)
{
	KUNIT_EXPECT_EQ(test, ctx->links, n - 1);
	KUNIT_ASSERT_TRUE(test, work_busy(&ctx->dcp->ext_link_work));
	complete(&ctx->link_go);
	flush_work(&ctx->dcp->ext_link_work);
	KUNIT_EXPECT_EQ(test, ctx->links, n);
}

static void dcp_s2r_test_hotplug(struct work_struct *work)
{
	container_of(work, struct dcp_s2r_test_ctx, con.hotplug_wq)->hotplugs++;
}

/* What comes of a CRTC's power-on and power-off in the firmware */
static void dcp_s2r_test_t8152_poweron(struct apple_dcp *dcp)
{
	dcp_s2r_test_ctx_of(dcp)->powerons++;
}

static bool dcp_s2r_test_t8152_poweroff(struct apple_dcp *dcp, bool pipe_unplugged)
{
	dcp_s2r_test_ctx_of(dcp)->poweroffs++;
	return true;
}

static void dcp_s2r_test_t8152_cleanup(void *data)
{
	struct dcp_s2r_test_ctx *ctx = data;

	dcp_hdmi_disable(ctx->dcp);
	complete_all(&ctx->link_go);
	complete_all(&ctx->connect_go);
	cancel_delayed_work_sync(&ctx->link_release);
	flush_work(&ctx->dcp->ext_link_work);
	cancel_delayed_work_sync(&ctx->dcp->ext_plug_wq);
	cancel_delayed_work_sync(&ctx->dcp->hdmi_converter_off_wq);
	cancel_delayed_work_sync(&ctx->dcp->typec_reconnect_wq);
	cancel_work_sync(&ctx->con.hotplug_wq);
	cancel_work_sync(&ctx->con.bl_sync_wq);
}

static void dcp_s2r_test_t8152_quiesce(struct apple_dcp *dcp)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(NULL);

	ctx->quiesced = true;
}

/* The sleep driver's side: it is handed the stop of a firmware that is quiet, but runs. */
static int dcp_s2r_test_commit_register(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_FALSE(test, ctx->registered);
	KUNIT_EXPECT_TRUE(test, ctx->quiesced);
	KUNIT_EXPECT_TRUE(test, ctx->dcp_dark && ctx->disp_dark);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->s2r_fw_down));
	ctx->quiesced = false;
	if (ctx->register_ret)
		return ctx->register_ret;
	ctx->registered = true;
	return 0;
}

/* And what became of it: the commit stopped the firmware, or the sleep was refused before. */
static bool dcp_s2r_test_commit_disarm(struct apple_dcp *dcp)
{
	struct kunit *test;
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(&test);

	KUNIT_EXPECT_TRUE(test, ctx->registered && dcp->commit_stop_armed);
	ctx->registered = false;
	dcp->commit_stop_armed = false;
	WRITE_ONCE(dcp->s2r_fw_down, ctx->slept);
	return ctx->slept;
}

/*
 * What dcp_dptx_connect_report() asks of the converter before it connects the port. The output
 * has been set up by then, and with it the converter's supply.
 */
static void dcp_s2r_test_hdmi_connect(struct kunit *test, struct dcp_s2r_test_ctx *ctx)
{
	KUNIT_EXPECT_EQ(test, ctx->hdmi_lines[DCP_S2R_TEST_HDMI_CONVERTER], 1);
	ctx->hdmi_connects++;
	if (dcp_fabric_hdmi_converter_wake(ctx->dcp))
		ctx->hdmi_cold_connects++;
	KUNIT_EXPECT_EQ(test, ctx->hdmi_lines[DCP_S2R_TEST_HDMI_CONVERTER], 1);
}

/*
 * A port that is connected is left alone, unless its last release failed. Otherwise what its
 * connect needs is there by then.
 */
static int dcp_s2r_test_t8152_connect(struct apple_dcp *dcp, u32 port)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_ctx_of(dcp);
	struct kunit *test = ctx->test;

	if (dcp->dptxport[0].connected && !dcp->dptxport[0].release_timed_out)
		return 0;
	if (ctx->connect_blocks) {
		complete(&ctx->connecting);
		wait_for_completion(&ctx->connect_go);
	}
	KUNIT_EXPECT_TRUE(test, dcp->typec_work_enabled);
	KUNIT_EXPECT_FALSE(test, dcp->iomfb.presentation_paused);
	if (dcp_is_typec_output(dcp)) {
		KUNIT_EXPECT_PTR_EQ(test, dcp->active_typec_route, &ctx->route);
		ctx->typec_connects++;
	} else {
		dcp_s2r_test_hdmi_connect(test, ctx);
	}
	dcp->dptxport[0].connected = true;
	dcp->dptxport[0].release_timed_out = false;
	if (ctx->plug_at_connect)
		dcp_ext_plug_done(dcp, true);
	return 0;
}

/* One of the T8152's display processors without a panel, with its firmware running */
static struct dcp_s2r_test_ctx *dcp_s2r_t8152_setup(struct kunit *test,
						    const struct apple_dcp_hw_data *hw,
						    const char *compatible)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_setup(test, hw);
	struct apple_dcp *dcp = ctx->dcp;

	ctx->compatible.name = "compatible";
	ctx->compatible.value = (void *)compatible;
	ctx->compatible.length = strlen(compatible) + 1;
	ctx->node.properties = &ctx->compatible;
	dcp->fw_compat = DCP_FIRMWARE_V_27_0;
	dcp->v27_methods = iomfb_v27_methods("27.2.0");
	KUNIT_ASSERT_NOT_NULL(test, dcp->v27_methods);
	dcp->coproc_reg = (void __iomem *)ctx->coproc_regs;

	dcp_s2r_t8103_13_5_dpms_init_unbind_works(dcp);
	iomfb_queue_init(dcp);
	spin_lock_init(&dcp->hdr.lock);
	mutex_init(&dcp->hdmi_converter_lock);
	INIT_WORK(&dcp->s2r_prewarm_work, dcp_s2r_test_noop_work);
	INIT_DELAYED_WORK(&dcp->s2r_prewarm_off_wq, dcp_s2r_test_noop_work);
	dcp->typec_work_enabled = true;
	dev_set_drvdata(dcp->dev, dcp);

	ctx->test = test;
	init_completion(&dcp->typec_iomfb_hpd_ready);
	init_completion(&ctx->link_go);
	init_completion(&ctx->connecting);
	init_completion(&ctx->connect_go);
	INIT_DELAYED_WORK(&ctx->link_release, dcp_s2r_test_link_release);
	INIT_WORK(&dcp->ext_link_work, dcp_s2r_test_link_work);
	INIT_DELAYED_WORK(&dcp->ext_plug_wq, dcp_ext_plug_work);
	INIT_WORK(&ctx->con.hotplug_wq, dcp_s2r_test_hotplug);
	INIT_WORK(&ctx->con.bl_sync_wq, dcp_s2r_test_noop_work);
	KUNIT_ASSERT_EQ(test, kunit_add_action_or_reset(test, dcp_s2r_test_t8152_cleanup, ctx), 0);

	kunit_activate_static_stub(test, dcp_s2r_find_darts, dcp_s2r_test_find_darts);
	kunit_activate_static_stub(test, dcp_s2r_put_darts, dcp_s2r_test_put_darts);
	kunit_activate_static_stub(test, dcp_s2r_dart_power_dark, dcp_s2r_test_t8152_dark);
	kunit_activate_static_stub(test, dcp_s2r_500, dcp_s2r_test_t8152_release);
	kunit_activate_static_stub(test, dcp_s2r_ext_dptx_settle, dcp_s2r_test_t8152_settle);
	kunit_activate_static_stub(test, dcp_s2r_ext_quiesce_endpoints,
				   dcp_s2r_test_t8152_quiesce);
	kunit_activate_static_stub(test, dcp_t8152_commit_register, dcp_s2r_test_commit_register);
	kunit_activate_static_stub(test, dcp_commit_stop_disarm, dcp_s2r_test_commit_disarm);
	kunit_activate_static_stub(test, dcp_dptx_connect, dcp_s2r_test_t8152_connect);
	kunit_activate_static_stub(test, _dcp_poweron, dcp_s2r_test_t8152_poweron);
	kunit_activate_static_stub(test, _dcp_poweroff, dcp_s2r_test_t8152_poweroff);
	return ctx;
}

/* Its display, lit before the sleep: @dcp drives the connector DRM has for it. */
static void dcp_s2r_test_t8152_display(struct dcp_s2r_test_ctx *ctx)
{
	struct apple_dcp *dcp = ctx->dcp;

	ctx->con.dcp = to_platform_device(dcp->dev);
	ctx->con.connected = true;
	dcp->connector = &ctx->con;
	dcp->dptxport[0].connected = true;
	dcp_mode_set_valid(&dcp->mode_state, true);
}

/* T8152's HDMI output as probe leaves it, with a display attached */
static struct dcp_s2r_test_ctx *dcp_s2r_t8152_hdmi_setup(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_setup(test, &apple_dcp_hw_t8152,
							   "apple,t8152-dcp");
	struct apple_dcp *dcp = ctx->dcp;
	struct gpio_chip *gc = &ctx->hdmi_gc;
	struct device *dev;

	dev = kunit_device_register(test, "dcp-s2r-hdmi-lines");
	KUNIT_ASSERT_NOT_ERR_OR_NULL(test, dev);
	gc->label = "dcp-s2r-hdmi-lines";
	gc->owner = THIS_MODULE;
	gc->parent = dev;
	gc->base = -1;
	gc->ngpio = DCP_S2R_TEST_HDMI_LINES;
	gc->get_direction = dcp_s2r_test_line_direction;
	gc->get = dcp_s2r_test_line_get;
	gc->set = dcp_s2r_test_line_set;
	KUNIT_ASSERT_EQ(test, devm_gpiochip_add_data(dev, gc, ctx), 0);

	ctx->hdmi_lines[DCP_S2R_TEST_HDMI_HPD] = 1;
	dcp->hdmi_hpd = dcp_s2r_test_line(test, gc, DCP_S2R_TEST_HDMI_HPD, GPIOD_IN);
	dcp->hdmi_pwren = dcp_s2r_test_line(test, gc, DCP_S2R_TEST_HDMI_5V, GPIOD_OUT_HIGH);
	dcp->dp2hdmi_pwren = dcp_s2r_test_line(test, gc, DCP_S2R_TEST_HDMI_CONVERTER,
					       GPIOD_OUT_HIGH);
	dcp->hdmi_converter_on = true;
	/* No such interrupt: disabling and enabling it does nothing. */
	dcp->hdmi_hpd_irq = INT_MAX;
	dcp->fixed_phy = (struct phy *)1;
	dcp_s2r_test_t8152_display(ctx);
	dcp->fixed_connector = &ctx->con;
	dcp->fixed_connector_type = DRM_MODE_CONNECTOR_HDMIA;
	KUNIT_ASSERT_EQ(test, dcp_hdmi_init(dcp), 0);
	KUNIT_ASSERT_NOT_NULL(test, dcp->hdmi);
	dcp_hdmi_bind(dcp);
	dcp_hdmi_enable(dcp);
	/* Lit before the sleep, and then off for it */
	dcp_hdmi_set_crtc(dcp, true);
	dcp_hdmi_set_crtc(dcp, false);
	return ctx;
}

/* The port controller's answer. One that can't vouch for the display has it given up. */
static bool dcp_s2r_test_ask_port(struct device_node *np, void (*gone)(void *data), void *data)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(NULL);

	ctx->port_asked++;
	if (ctx->port_changed)
		gone(data);
	return !ctx->port_changed;
}

static int dcp_s2r_test_typec_disconnect(struct platform_device *pdev, u32 port)
{
	struct apple_dcp *dcp = platform_get_drvdata(pdev);

	WRITE_ONCE(dcp->typec_cable_connected, false);
	disconnected_hpd_event(dcp->connector);
	return 0;
}

/* The display of a T8152's processor is on a USB-C port. */
static void dcp_s2r_test_t8152_port(struct kunit *test, struct dcp_s2r_test_ctx *ctx)
{
	struct apple_dcp_typec_route *route = &ctx->route;
	struct apple_dcp_typec_port *port = &ctx->port;
	struct apple_dcp *dcp = ctx->dcp;

	mutex_init(&dcp->tb_lock);
	mutex_init(&dcp->external_lock);
	mutex_init(&dcp->modes_lock);
	init_waitqueue_head(&dcp->typec_fw_wq);
	spin_lock_init(&dcp->metadata.lock);
	INIT_LIST_HEAD(&port->routes);
	INIT_DELAYED_WORK(&port->dpms_off_unplug_wq, dcp_s2r_test_noop_work);
	route->dcp = dcp;
	route->port = port;
	list_add_tail(&route->port_link, &port->routes);
	/* No crossbar here: see dcp-fabric-topology-test.c. */
	route->deactivate_xbar_done = true;
	route->selected = true;
	port->owner = route;
	port->dp_wanted = true;
	port->dp_hpd = true;
	port->hpd = true;
	port->applied_valid = true;
	dcp->active_typec_route = route;
	dcp->typec_connector = &ctx->con;
	dcp->typec_cable_connected = true;
	dcp_s2r_test_t8152_display(ctx);
	kunit_activate_static_stub(test, dcp_typec_ask_port, dcp_s2r_test_ask_port);
	kunit_activate_static_stub(test, dcp_dptx_disconnect_oob, dcp_s2r_test_typec_disconnect);
}

/* T8152's HDMI processor, which drives a display on a USB-C port */
static struct dcp_s2r_test_ctx *dcp_s2r_t8152_hybrid_setup(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hdmi_setup(test);

	ctx->dcp->fixed_connector = &ctx->idle_con;
	dcp_s2r_test_t8152_port(test, ctx);
	return ctx;
}

/* T8152's second processor, for USB-C ports only */
static struct dcp_s2r_test_ctx *dcp_s2r_t8152_typec_setup(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_setup(test, &apple_dcp_hw_t8152_dcpext,
							   "apple,t8152-dcpext");

	ctx->dcp->fixed_connector_type = DRM_MODE_CONNECTOR_USB;
	dcp_s2r_test_t8152_port(test, ctx);
	return ctx;
}

static int dcp_s2r_test_deep_suspend(struct apple_dcp *dcp)
{
	int ret;

	pm_set_suspend_via_firmware();
	ret = dcp_platform_suspend(dcp->dev);
	pm_suspend_clear_flags();
	return ret;
}

/* With @slept the sleep got to its commit, otherwise it was refused before that. */
static int dcp_s2r_test_deep_resume(struct apple_dcp *dcp, bool slept)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_test_current(NULL);
	int ret;

	ctx->slept = slept;
	if (slept)
		pm_set_resume_via_firmware();
	ret = dcp_platform_resume(dcp->dev);
	pm_suspend_clear_flags();
	return ret;
}

/* Nothing else may touch the link: neither its works nor the HPD interrupt are on. */
static void dcp_s2r_test_t8152_link_held(struct kunit *test, struct dcp_s2r_test_ctx *ctx,
					 bool held)
{
	struct apple_dcp *dcp = ctx->dcp;

	KUNIT_EXPECT_EQ(test, dcp->t8152_link_down, held);
	KUNIT_EXPECT_EQ(test, dcp->typec_work_enabled, !held);
	KUNIT_EXPECT_EQ(test, dcp->s2r_hdmi_irq_disabled, held && dcp->hdmi_hpd_irq);
}

/* Suspended, or left off: what its display needs is held back. */
static void dcp_s2r_test_t8152_held(struct kunit *test, struct dcp_s2r_test_ctx *ctx, bool held)
{
	KUNIT_EXPECT_EQ(test, ctx->dcp_dark, held);
	KUNIT_EXPECT_EQ(test, ctx->disp_dark, held);
	KUNIT_EXPECT_EQ(test, ctx->dcp->iomfb.presentation_paused, held);
	dcp_s2r_test_t8152_link_held(test, ctx, held);
}

/* After the resume: the firmware runs, and the link is the link work's. */
static void dcp_s2r_test_t8152_resumed(struct kunit *test, struct dcp_s2r_test_ctx *ctx)
{
	KUNIT_EXPECT_FALSE(test, ctx->dcp_dark || ctx->disp_dark);
	KUNIT_EXPECT_FALSE(test, ctx->dcp->iomfb.presentation_paused);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(ctx->dcp->ext_relinking));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(ctx->con.connected));
	dcp_s2r_test_t8152_link_held(test, ctx, true);
}

/* What dcpep_cb_hotplug() does for a plug */
static void dcp_s2r_test_t8152_cb_plug(struct dcp_s2r_test_ctx *ctx)
{
	struct apple_dcp *dcp = ctx->dcp;

	if (READ_ONCE(dcp->ext_plug_wait))
		dcp_ext_plug_done(dcp, true);
	dcp_hdmi_replugged(dcp);
	if (dcp_mode_hotplug(&dcp->mode_state, true, &ctx->con.connected) & DCP_HOTPLUG_NOTIFY)
		dcp_queue_hotplug(&ctx->con);
}

/* The firmware reports the display plugged, which ends the wait for it. */
static void dcp_s2r_test_t8152_plug(struct kunit *test, struct dcp_s2r_test_ctx *ctx)
{
	unsigned int hotplugs;

	flush_work(&ctx->con.hotplug_wq);
	hotplugs = ctx->hotplugs;
	KUNIT_EXPECT_TRUE(test, READ_ONCE(ctx->dcp->ext_plug_wait));
	dcp_s2r_test_t8152_cb_plug(ctx);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(ctx->dcp->ext_relinking));
	KUNIT_EXPECT_FALSE(test, READ_ONCE(ctx->dcp->mode_state.unplug_held));
	flush_work(&ctx->con.hotplug_wq);
	KUNIT_EXPECT_GT(test, ctx->hotplugs, hotplugs);
}

/*
 * T8152: the HDMI converter is off in a deep sleep, and the link work after the wake powers it
 * up for a connect that takes it for a cold one. The port's +5 V stays on.
 */
static void dcp_s2r_t8152_converter_off_in_sleep(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hdmi_setup(test);
	struct apple_dcp *dcp = ctx->dcp;
	unsigned int sleep;

	for (sleep = 1; sleep <= 2; sleep++) {
		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_lines[DCP_S2R_TEST_HDMI_CONVERTER], 0);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_lines[DCP_S2R_TEST_HDMI_5V], 1);

		/* Nothing of the link is in the resume. */
		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
		KUNIT_EXPECT_EQ(test, ctx->nops, sleep);
		KUNIT_EXPECT_EQ(test, ctx->ops[sleep - 1], DCP_S2R_TEST_EXT_RTKIT_SLEEP);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, sleep - 1);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_lines[DCP_S2R_TEST_HDMI_CONVERTER], 0);
		dcp_s2r_test_t8152_resumed(test, ctx);

		dcp_s2r_test_link(test, ctx, sleep);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, sleep);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_cold_connects, sleep);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_lines[DCP_S2R_TEST_HDMI_CONVERTER], 1);
		KUNIT_EXPECT_FALSE(test, delayed_work_pending(&dcp->hdmi_converter_off_wq));
		dcp_s2r_test_t8152_held(test, ctx, false);
		dcp_s2r_test_t8152_plug(test, ctx);
	}

	/*
	 * The display went meanwhile: no connect, nothing to wait for, and DRM learns of it. The
	 * converter is to go off again.
	 */
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	ctx->hdmi_lines[DCP_S2R_TEST_HDMI_HPD] = 0;
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
	dcp_s2r_test_link(test, ctx, 3);
	KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, 2U);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(ctx->con.connected));
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking) || READ_ONCE(dcp->ext_plug_wait));
	KUNIT_EXPECT_TRUE(test, cancel_delayed_work_sync(&dcp->hdmi_converter_off_wq));
	dcp_s2r_test_t8152_held(test, ctx, false);
}

/*
 * T8152: the suspend only hands the stop over. A sleep that is refused before its commit
 * finds the firmware running, so nothing is started again. The display is connected as after
 * a sleep, through a converter that boots, which it only does once it was off for long enough.
 * A sleep that happens next restarts the firmware.
 */
static void dcp_s2r_t8152_refused_sleep(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hdmi_setup(test);
	struct apple_dcp *dcp = ctx->dcp;
	unsigned int sleep;
	bool slept;

	for (sleep = 1; sleep <= 3; sleep++) {
		slept = sleep == 3;
		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
		KUNIT_EXPECT_TRUE(test, ctx->registered);
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->s2r_fw_down));
		KUNIT_EXPECT_EQ(test, ctx->hdmi_lines[DCP_S2R_TEST_HDMI_CONVERTER], 0);
		dcp_s2r_test_t8152_held(test, ctx, true);

		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, slept), 0);
		KUNIT_EXPECT_EQ(test, ctx->nops, slept);
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->crashed));
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->s2r_fw_down));
		dcp_s2r_test_t8152_resumed(test, ctx);

		dcp_s2r_test_link(test, ctx, sleep);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, sleep);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_cold_connects, sleep);
		KUNIT_EXPECT_GE(test, ctx->hdmi_converter_off_us,
				DCP_T8152_CONVERTER_OFF_MS * USEC_PER_MSEC);
		dcp_s2r_test_t8152_held(test, ctx, false);
		dcp_s2r_test_t8152_plug(test, ctx);
	}
}

/*
 * T8152: a DART that is still busy, or a stop that can't be handed over, refuses the sleep.
 * The PM core calls no resume then, so the suspend itself has the display connected again. Its
 * converter has stayed on.
 */
static void dcp_s2r_t8152_failed_suspend(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hdmi_setup(test);
	struct device *dark_fails[] = { &ctx->disp_dart, &ctx->dcp_dart, NULL };
	struct apple_dcp *dcp = ctx->dcp;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(dark_fails); i++) {
		ctx->dark_fails = dark_fails[i];
		ctx->register_ret = dark_fails[i] ? 0 : -ENOSPC;
		KUNIT_EXPECT_EQ(test, dcp_s2r_test_deep_suspend(dcp),
				dark_fails[i] ? -EBUSY : -ENOSPC);
		KUNIT_EXPECT_FALSE(test, ctx->registered);
		KUNIT_EXPECT_FALSE(test, dcp->commit_stop_armed);
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->crashed));
		dcp_s2r_test_t8152_resumed(test, ctx);

		dcp_s2r_test_link(test, ctx, i + 1);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, i + 1);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_cold_connects, 0U);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_lines[DCP_S2R_TEST_HDMI_CONVERTER], 1);
		dcp_s2r_test_t8152_held(test, ctx, false);
		dcp_s2r_test_t8152_plug(test, ctx);
	}
	KUNIT_EXPECT_EQ(test, ctx->nops, 0U);
}

static int dcp_s2r_test_disconnect_fails(struct apple_dcp *dcp)
{
	return dcp_s2r_test_ctx_of(dcp)->disconnect_ret;
}

/*
 * T8152: the firmware doesn't release the link in time, or refuses to, and that refuses the sleep
 * as well. Whether the link is still up is not known. So it is set up again in every case, and DRM
 * waits for the plug of that.
 */
static void dcp_s2r_test_t8152_not_released(struct kunit *test, struct dcp_s2r_test_ctx *ctx)
{
	static const int errors[] = { -ETIMEDOUT, -EIO };
	struct apple_dcp *dcp = ctx->dcp;
	unsigned int i, setups = ctx->hdmi_setups;

	kunit_activate_static_stub(test, dcp_s2r_ext_disconnect, dcp_s2r_test_disconnect_fails);
	for (i = 0; i < ARRAY_SIZE(errors); i++) {
		ctx->disconnect_ret = errors[i];
		KUNIT_EXPECT_EQ(test, dcp_s2r_test_deep_suspend(dcp), errors[i]);
		KUNIT_EXPECT_FALSE(test, ctx->registered);
		dcp_s2r_test_t8152_resumed(test, ctx);
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->mode_state.valid));
		KUNIT_EXPECT_TRUE(test, dcp_external_pipe_off(to_platform_device(dcp->dev)));

		dcp_s2r_test_link(test, ctx, i + 1);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_connects + ctx->typec_connects, i + 1);
		KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->ext_relinking));
		KUNIT_EXPECT_TRUE(test, delayed_work_pending(&dcp->ext_plug_wq));
		dcp_s2r_test_t8152_held(test, ctx, false);
		dcp_s2r_test_t8152_plug(test, ctx);
		KUNIT_EXPECT_TRUE(test, READ_ONCE(ctx->con.connected));
		dcp_mode_set_valid(&dcp->mode_state, true);
	}
	/* The HDMI port's converter has been on, and its output isn't set up under a live link. */
	KUNIT_EXPECT_EQ(test, ctx->hdmi_cold_connects, 0U);
	KUNIT_EXPECT_EQ(test, ctx->hdmi_setups, setups);
}

static void dcp_s2r_t8152_hdmi_not_released(struct kunit *test)
{
	dcp_s2r_test_t8152_not_released(test, dcp_s2r_t8152_hdmi_setup(test));
}

static void dcp_s2r_t8152_hybrid_not_released(struct kunit *test)
{
	dcp_s2r_test_t8152_not_released(test, dcp_s2r_t8152_hybrid_setup(test));
}

static void dcp_s2r_t8152_typec_not_released(struct kunit *test)
{
	dcp_s2r_test_t8152_not_released(test, dcp_s2r_t8152_typec_setup(test));
}

/* The display stays off without its firmware, and the next deep sleep is refused. */
static void dcp_s2r_test_t8152_lost(struct kunit *test, bool slept)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hdmi_setup(test);
	struct apple_dcp *dcp = ctx->dcp;
	unsigned int hotplugs;

	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	flush_work(&ctx->con.hotplug_wq);
	hotplugs = ctx->hotplugs;
	ctx->rtkit_wake_ret = -ETIMEDOUT;
	WRITE_ONCE(dcp->crashed, !slept);
	KUNIT_EXPECT_EQ(test, dcp_s2r_test_deep_resume(dcp, slept), 0);
	/* The hotplug work then takes the display away from DRM. */
	flush_work(&ctx->con.hotplug_wq);
	KUNIT_EXPECT_EQ(test, ctx->hotplugs, hotplugs + 1);
	KUNIT_EXPECT_EQ(test, ctx->nops, slept);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->crashed));
	KUNIT_EXPECT_EQ(test, READ_ONCE(dcp->s2r_fw_down), slept);
	/* No link comes back, and DRM doesn't wait for one. */
	KUNIT_EXPECT_FALSE(test, work_busy(&dcp->ext_link_work));
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking));
	dcp_s2r_test_t8152_held(test, ctx, true);

	/* Refused before anything is touched, so nothing is given back either. */
	KUNIT_EXPECT_EQ(test, dcp_s2r_test_deep_suspend(dcp), -EBUSY);
	KUNIT_EXPECT_FALSE(test, ctx->registered);
	KUNIT_EXPECT_FALSE(test, work_busy(&dcp->ext_link_work));
	KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, 0U);
	dcp_s2r_test_t8152_held(test, ctx, true);
}

/* T8152: the firmware crashed after the suspend, and the sleep was refused before its commit. */
static void dcp_s2r_t8152_crashed_before_commit(struct kunit *test)
{
	dcp_s2r_test_t8152_lost(test, false);
}

/* T8152: the firmware did not come back from a sleep that happened. */
static void dcp_s2r_t8152_restart_failed(struct kunit *test)
{
	dcp_s2r_test_t8152_lost(test, true);
}

/* T8152: the firmware crashes between the resume and the link work, which calls it no more. */
static void dcp_s2r_t8152_crashed_before_link(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hdmi_setup(test);
	struct apple_dcp *dcp = ctx->dcp;

	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
	WRITE_ONCE(dcp->crashed, true);
	dcp_s2r_test_link(test, ctx, 1);
	KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, 0U);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking));
	dcp_s2r_test_t8152_link_held(test, ctx, true);
}

/*
 * T8152: DRM's resume turns the CRTC on, and that may come at any time of the display's way
 * back. Until the plug the firmware hears nothing of it. The pipe is powered on once, with the
 * first mode set from then on, and a CRTC that DRM turns off meanwhile stays off.
 */
static void dcp_s2r_test_t8152_crtc_on(struct kunit *test, struct dcp_s2r_test_ctx *ctx)
{
	struct apple_dcp *dcp = ctx->dcp;
	struct platform_device *pdev = to_platform_device(dcp->dev);
	enum { AT_RESUME, AFTER_LINK, AFTER_PLUG, OFF_AGAIN, N };
	unsigned int when, sleep = 0;
	bool typec = dcp_is_typec_output(dcp);

	for (when = AT_RESUME; when < N; when++) {
		dcp_crtc_poweroff(pdev);
		KUNIT_EXPECT_EQ(test, READ_ONCE(dcp->typec_crtc_off), typec);
		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
		dcp_s2r_test_t8152_resumed(test, ctx);
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->mode_state.valid));
		ctx->powerons = 0;
		ctx->poweroffs = 0;

		if (when == AT_RESUME || when == OFF_AGAIN)
			KUNIT_EXPECT_EQ(test, dcp_poweron(pdev), 0);
		dcp_s2r_test_link(test, ctx, ++sleep);
		KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->ext_relinking));
		if (when == AFTER_LINK)
			KUNIT_EXPECT_EQ(test, dcp_poweron(pdev), 0);
		if (when == OFF_AGAIN)
			KUNIT_EXPECT_FALSE(test, dcp_crtc_poweroff(pdev));
		KUNIT_EXPECT_EQ(test, ctx->powerons + ctx->poweroffs, 0U);
		KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->ext_relinking));
		/* The hotplug worker sets the mode of a USB-C display only with its CRTC on. */
		KUNIT_EXPECT_EQ(test, READ_ONCE(dcp->typec_crtc_off),
				typec && when >= AFTER_PLUG);

		dcp_s2r_test_t8152_plug(test, ctx);
		KUNIT_EXPECT_TRUE(test, dcp_external_pipe_off(pdev));
		KUNIT_EXPECT_EQ(test, dcp_poweron(pdev), 0);
		KUNIT_EXPECT_EQ(test, ctx->powerons, 1U);
		KUNIT_EXPECT_FALSE(test, dcp_external_pipe_off(pdev));
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->typec_crtc_off));
		dcp_mode_set_valid(&dcp->mode_state, true);
	}
	/* Each link was set up once, by the link work alone. */
	KUNIT_EXPECT_EQ(test, ctx->hdmi_connects + ctx->typec_connects, sleep);
}

static void dcp_s2r_t8152_hdmi_crtc_on(struct kunit *test)
{
	dcp_s2r_test_t8152_crtc_on(test, dcp_s2r_t8152_hdmi_setup(test));
}

static void dcp_s2r_t8152_hybrid_crtc_on(struct kunit *test)
{
	dcp_s2r_test_t8152_crtc_on(test, dcp_s2r_t8152_hybrid_setup(test));
}

static void dcp_s2r_t8152_typec_crtc_on(struct kunit *test)
{
	dcp_s2r_test_t8152_crtc_on(test, dcp_s2r_t8152_typec_setup(test));
}

/*
 * T8152: the display leaves while its plug is waited for. That ends the wait: its CRTC goes off
 * as after any unplug, and the next display is powered on as any other.
 */
static void dcp_s2r_test_t8152_left(struct kunit *test, struct dcp_s2r_test_ctx *ctx)
{
	struct apple_dcp *dcp = ctx->dcp;
	struct platform_device *pdev = to_platform_device(dcp->dev);
	unsigned long start;

	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
	KUNIT_EXPECT_EQ(test, dcp_poweron(pdev), 0);
	dcp_s2r_test_link(test, ctx, 1);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->ext_relinking) && READ_ONCE(dcp->ext_plug_wait));

	if (dcp_is_typec_output(dcp)) {
		dcp->typec_unplugs++;
		WRITE_ONCE(dcp->typec_cable_connected, false);
	} else {
		ctx->hdmi_lines[DCP_S2R_TEST_HDMI_HPD] = 0;
	}
	disconnected_hpd_event(&ctx->con);
	KUNIT_EXPECT_EQ(test, ctx->poweroffs, 0U);
	start = jiffies;
	dcp_crtc_poweroff(pdev);
	KUNIT_EXPECT_EQ(test, ctx->poweroffs, 1U);
	/* The firmware never had it plugged in, so there is no report of its unplug to wait for. */
	KUNIT_EXPECT_LT(test, jiffies_to_msecs(jiffies - start), DCP_TYPEC_FW_UNPLUG_MS / 2);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking) || READ_ONCE(dcp->ext_plug_wait));
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->typec_crtc_off));

	KUNIT_EXPECT_EQ(test, ctx->powerons, 0U);
	KUNIT_EXPECT_EQ(test, dcp_poweron(pdev), 0);
	KUNIT_EXPECT_EQ(test, ctx->powerons, 1U);
}

static void dcp_s2r_t8152_hdmi_left(struct kunit *test)
{
	dcp_s2r_test_t8152_left(test, dcp_s2r_t8152_hdmi_setup(test));
}

static void dcp_s2r_t8152_hybrid_left(struct kunit *test)
{
	dcp_s2r_test_t8152_left(test, dcp_s2r_t8152_hybrid_setup(test));
}

static void dcp_s2r_t8152_typec_left(struct kunit *test)
{
	dcp_s2r_test_t8152_left(test, dcp_s2r_t8152_typec_setup(test));
}

/* On other SoCs such a CRTC keeps its state while its display relinks. */
static void dcp_s2r_relinking_crtc_elsewhere(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_setup(test, &apple_dcp_hw_t6041_dcpext,
							   "apple,t6041-dcpext");
	struct apple_dcp *dcp = ctx->dcp;
	struct platform_device *pdev = to_platform_device(dcp->dev);

	dcp->fixed_connector_type = DRM_MODE_CONNECTOR_USB;
	dcp->typec_cable_connected = true;
	WRITE_ONCE(dcp->ext_relinking, true);
	WRITE_ONCE(dcp->typec_crtc_off, true);
	KUNIT_EXPECT_EQ(test, dcp_poweron(pdev), 0);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->typec_crtc_off));
	WRITE_ONCE(dcp->typec_crtc_off, false);
	KUNIT_EXPECT_FALSE(test, dcp_crtc_poweroff(pdev));
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->typec_crtc_off));
	KUNIT_EXPECT_EQ(test, ctx->powerons + ctx->poweroffs, 0U);
	/* Their sleeps and unbinds have nothing to wait for. */
	dcp_t8152_link_stop(dcp);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->ext_relinking));
}

/* T8152: the plug comes before the connect returns. It counts, and nothing waits after it. */
static void dcp_s2r_t8152_early_plug(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hdmi_setup(test);
	struct apple_dcp *dcp = ctx->dcp;

	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
	ctx->plug_at_connect = true;
	dcp_s2r_test_link(test, ctx, 1);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking) || READ_ONCE(dcp->ext_plug_wait));
	KUNIT_EXPECT_FALSE(test, delayed_work_pending(&dcp->ext_plug_wq));
	flush_work(&ctx->con.hotplug_wq);
	KUNIT_EXPECT_EQ(test, ctx->hotplugs, 1U);
}

/*
 * T8152: an HDMI display that never reports back. DRM is not held up for longer than that wait.
 * Until the display counts as unplugged or is plugged in, its mode set waits
 * (dcp_mode_await_plug()).
 */
static void dcp_s2r_t8152_no_plug(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hdmi_setup(test);
	struct apple_dcp *dcp = ctx->dcp;
	unsigned int hotplugs;

	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
	dcp_s2r_test_link(test, ctx, 1);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->ext_relinking));
	KUNIT_EXPECT_TRUE(test, delayed_work_pending(&dcp->ext_plug_wq));
	flush_work(&ctx->con.hotplug_wq);
	hotplugs = ctx->hotplugs;

	mod_delayed_work(system_dfl_wq, &dcp->ext_plug_wq, 0);
	flush_delayed_work(&dcp->ext_plug_wq);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking) || READ_ONCE(dcp->ext_plug_wait));
	flush_work(&ctx->con.hotplug_wq);
	KUNIT_EXPECT_EQ(test, ctx->hotplugs, hotplugs + 1);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(ctx->con.connected));
	KUNIT_EXPECT_TRUE(test, dcp_mode_await_plug(&dcp->mode_state, &ctx->con.connected));

	/* Its plug comes after all. */
	dcp_s2r_test_t8152_cb_plug(ctx);
	KUNIT_EXPECT_FALSE(test, dcp_mode_await_plug(&dcp->mode_state, &ctx->con.connected));
	flush_work(&ctx->con.hotplug_wq);
	KUNIT_EXPECT_EQ(test, ctx->hotplugs, hotplugs + 2);
}

/*
 * T8152: the next sleep begins while the link work still runs. It waits for it, whatever its
 * kind. Then a deep sleep takes the link down again and waits for its plug no longer, and a
 * suspend-to-idle leaves both as they are.
 */
static void dcp_s2r_t8152_next_sleep(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hdmi_setup(test);
	struct apple_dcp *dcp = ctx->dcp;
	unsigned int sleep;

	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	for (sleep = 1; sleep <= 3; sleep++) {
		/* Slept, refused, slept */
		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, sleep != 2), 0);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, sleep - 1);
		schedule_delayed_work(&ctx->link_release, msecs_to_jiffies(30));
		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
		KUNIT_EXPECT_FALSE(test, work_busy(&dcp->ext_link_work));
		KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, sleep);
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->dptxport[0].connected));
		KUNIT_EXPECT_FALSE(test, delayed_work_pending(&dcp->ext_plug_wq));
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_plug_wait));
		KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->ext_relinking));
		dcp_s2r_test_t8152_held(test, ctx, true);
	}

	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
	kunit_deactivate_static_stub(test, dcp_commit_stop_disarm);
	schedule_delayed_work(&ctx->link_release, msecs_to_jiffies(30));
	KUNIT_ASSERT_EQ(test, dcp_platform_suspend(dcp->dev), 0);
	KUNIT_EXPECT_FALSE(test, work_busy(&dcp->ext_link_work));
	KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, sleep);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->dptxport[0].connected));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->ext_relinking) && READ_ONCE(dcp->ext_plug_wait));
	KUNIT_ASSERT_EQ(test, dcp_platform_resume(dcp->dev), 0);
	KUNIT_EXPECT_EQ(test, ctx->links, sleep);
	KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, sleep);
	dcp_s2r_test_t8152_held(test, ctx, false);
	dcp_s2r_test_t8152_plug(test, ctx);
}

static void dcp_s2r_test_dark_wake(struct kunit *test, struct dcp_s2r_test_ctx *ctx)
{
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(ctx->dcp), 0);
	ctx->slept = true;
	pm_set_resume_via_firmware();
	pm_set_dark_wake();
	KUNIT_ASSERT_EQ(test, dcp_platform_resume(ctx->dcp->dev), 0);
	dcp_platform_complete(ctx->dcp->dev);
	pm_suspend_clear_flags();
	KUNIT_EXPECT_FALSE(test, work_busy(&ctx->dcp->ext_link_work));
	dcp_s2r_test_t8152_resumed(test, ctx);
}

/*
 * T8152: a dark wake sleeps again at once, so the link stays down through it, however many
 * follow. The full wake brings it back, or the end of a dark wake that no resume follows.
 */
static void dcp_s2r_test_t8152_dark_wakes(struct kunit *test, struct dcp_s2r_test_ctx *ctx)
{
	struct apple_dcp *dcp = ctx->dcp;
	unsigned int dark, round;

	for (round = 1; round <= 2; round++) {
		for (dark = 0; dark < 2; dark++)
			dcp_s2r_test_dark_wake(test, ctx);
		if (round == 1) {
			KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
			KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
		}
		dcp_platform_complete(dcp->dev);
		dcp_s2r_test_link(test, ctx, round);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_connects + ctx->typec_connects, round);
		dcp_s2r_test_t8152_held(test, ctx, false);
		/* Switched off once, its works take what is queued on them again. */
		flush_delayed_work(&dcp->typec_reconnect_wq);
		KUNIT_EXPECT_TRUE(test, queue_delayed_work(system_dfl_wq,
							   &dcp->typec_reconnect_wq, 0));
		dcp_s2r_test_t8152_plug(test, ctx);
	}
}

static void dcp_s2r_t8152_hdmi_dark_wake(struct kunit *test)
{
	dcp_s2r_test_t8152_dark_wakes(test, dcp_s2r_t8152_hdmi_setup(test));
}

static void dcp_s2r_t8152_typec_dark_wake(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_typec_setup(test);

	dcp_s2r_test_t8152_dark_wakes(test, ctx);
	/* Once for each link that came back */
	KUNIT_EXPECT_EQ(test, ctx->port_asked, 2U);
}

/*
 * T8152: the suspend after a dark wake fails. That brings the link back, and the end of this
 * sleep's transition, which finishes a dark wake otherwise, must not take it down again.
 */
static void dcp_s2r_test_t8152_dark_wake_failed(struct kunit *test,
						struct dcp_s2r_test_ctx *ctx)
{
	struct apple_dcp *dcp = ctx->dcp;

	dcp_s2r_test_dark_wake(test, ctx);
	ctx->register_ret = -ENOSPC;
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), -ENOSPC);
	dcp_s2r_test_link(test, ctx, 1);
	dcp_s2r_test_t8152_plug(test, ctx);
	KUNIT_EXPECT_EQ(test, dcp_poweron(to_platform_device(dcp->dev)), 0);
	dcp_mode_set_valid(&dcp->mode_state, true);

	dcp_platform_complete(dcp->dev);
	KUNIT_EXPECT_FALSE(test, work_busy(&dcp->ext_link_work));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->mode_state.valid));
	KUNIT_EXPECT_FALSE(test, dcp_external_pipe_off(to_platform_device(dcp->dev)));
}

static void dcp_s2r_t8152_hdmi_dark_wake_failed(struct kunit *test)
{
	dcp_s2r_test_t8152_dark_wake_failed(test, dcp_s2r_t8152_hdmi_setup(test));
}

static void dcp_s2r_t8152_typec_dark_wake_failed(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_typec_setup(test);

	dcp_s2r_test_t8152_dark_wake_failed(test, ctx);
	KUNIT_EXPECT_EQ(test, ctx->port_asked, 1U);
}

/*
 * T8152: the route of a USB-C display stays over the sleep. Its port controller is asked once
 * before the link is used again. If it doesn't vouch for the display, the port is free, for
 * what it finds there after the thaw, and DRM learns that the display left.
 */
static void dcp_s2r_t8152_typec_port(struct kunit *test)
{
	enum { REFUSED, SLEPT, CHANGED, N };
	unsigned int how;

	for (how = REFUSED; how < N; how++) {
		struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_typec_setup(test);
		struct apple_dcp_typec_port *port = &ctx->port;
		struct apple_dcp *dcp = ctx->dcp;
		bool kept = how != CHANGED;

		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
		dcp_s2r_test_t8152_held(test, ctx, true);
		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, how != REFUSED), 0);
		dcp_s2r_test_t8152_resumed(test, ctx);
		KUNIT_EXPECT_PTR_EQ(test, port->owner, &ctx->route);
		KUNIT_EXPECT_EQ(test, ctx->port_asked, 0U);

		ctx->port_changed = !kept;
		dcp_s2r_test_link(test, ctx, 1);
		KUNIT_EXPECT_EQ(test, ctx->port_asked, 1U);
		KUNIT_EXPECT_EQ(test, ctx->typec_connects, kept);
		KUNIT_EXPECT_PTR_EQ(test, port->owner, kept ? &ctx->route : NULL);
		KUNIT_EXPECT_PTR_EQ(test, dcp->active_typec_route, kept ? &ctx->route : NULL);
		KUNIT_EXPECT_EQ(test, port->applied_valid, kept);
		KUNIT_EXPECT_FALSE(test, port->sleep_held);
		KUNIT_EXPECT_EQ(test, READ_ONCE(ctx->con.connected), kept);
		KUNIT_EXPECT_EQ(test, READ_ONCE(dcp->ext_relinking), kept);
		dcp_s2r_test_t8152_held(test, ctx, false);
		if (kept)
			dcp_s2r_test_t8152_plug(test, ctx);
	}
}

/*
 * T8152: the firmware does not plug a USB-C display in again. After the wait DRM has it no more
 * than the firmware, whether its CRTC is on or off. Its port and its link stay, and a plug that
 * comes after all connects it again.
 */
static void dcp_s2r_test_t8152_overdue(struct kunit *test, struct dcp_s2r_test_ctx *ctx)
{
	struct apple_dcp *dcp = ctx->dcp;
	struct platform_device *pdev = to_platform_device(dcp->dev);
	unsigned int crtc_on, hotplugs;

	for (crtc_on = 0; crtc_on < 2; crtc_on++) {
		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
		if (crtc_on)
			KUNIT_EXPECT_EQ(test, dcp_poweron(pdev), 0);
		dcp_s2r_test_link(test, ctx, crtc_on + 1);
		KUNIT_EXPECT_TRUE(test, READ_ONCE(ctx->con.connected));
		KUNIT_EXPECT_TRUE(test, delayed_work_pending(&dcp->ext_plug_wq));
		flush_work(&ctx->con.hotplug_wq);
		hotplugs = ctx->hotplugs;

		mod_delayed_work(system_dfl_wq, &dcp->ext_plug_wq, 0);
		flush_delayed_work(&dcp->ext_plug_wq);
		KUNIT_EXPECT_FALSE(test, READ_ONCE(ctx->con.connected));
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->mode_state.valid));
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking) ||
				   READ_ONCE(dcp->ext_plug_wait));
		flush_work(&ctx->con.hotplug_wq);
		KUNIT_EXPECT_EQ(test, ctx->hotplugs, hotplugs + 1);
		KUNIT_EXPECT_PTR_EQ(test, dcp->active_typec_route, &ctx->route);
		KUNIT_EXPECT_PTR_EQ(test, ctx->port.owner, &ctx->route);
		KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->typec_cable_connected));
		KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->dptxport[0].connected));

		/* DRM turns its CRTC off, as after any unplug. */
		ctx->powerons = 0;
		ctx->poweroffs = 0;
		if (crtc_on)
			dcp_crtc_poweroff(pdev);
		KUNIT_EXPECT_EQ(test, ctx->poweroffs, crtc_on);

		dcp_s2r_test_t8152_cb_plug(ctx);
		KUNIT_EXPECT_TRUE(test, READ_ONCE(ctx->con.connected));
		flush_work(&ctx->con.hotplug_wq);
		KUNIT_EXPECT_EQ(test, ctx->hotplugs, hotplugs + 2);
		KUNIT_EXPECT_EQ(test, dcp_poweron(pdev), 0);
		KUNIT_EXPECT_EQ(test, ctx->powerons, 1U);
		KUNIT_EXPECT_FALSE(test, dcp_external_pipe_off(pdev));
		dcp_mode_set_valid(&dcp->mode_state, true);
	}
}

static void dcp_s2r_t8152_hybrid_overdue(struct kunit *test)
{
	dcp_s2r_test_t8152_overdue(test, dcp_s2r_t8152_hybrid_setup(test));
}

static void dcp_s2r_t8152_typec_overdue(struct kunit *test)
{
	dcp_s2r_test_t8152_overdue(test, dcp_s2r_t8152_typec_setup(test));
}

/*
 * T8152: the plug comes just as the wait for it ends. The wait ends under the lock that the plug
 * takes next, so the display can't be taken away after it. This needs a second CPU.
 */
static void dcp_s2r_t8152_plug_at_limit(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hybrid_setup(test);
	struct apple_dcp *dcp = ctx->dcp;

	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
	dcp_s2r_test_link(test, ctx, 1);

	scoped_guard(spinlock_irqsave, &dcp->mode_state.lock) {
		mod_delayed_work(system_dfl_wq, &dcp->ext_plug_wq, 0);
		mdelay(20);
		KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->ext_plug_wait));
		dcp_ext_plug_done(dcp, true);
	}
	flush_delayed_work(&dcp->ext_plug_wq);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(ctx->con.connected));
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking));
}

/* T8152: without its firmware a processor keeps no port. Another one may drive the display. */
static void dcp_s2r_t8152_typec_port_freed(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_typec_setup(test);
	struct apple_dcp *dcp = ctx->dcp;

	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	ctx->rtkit_wake_ret = -ETIMEDOUT;
	KUNIT_EXPECT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
	KUNIT_EXPECT_FALSE(test, work_busy(&dcp->ext_link_work));
	KUNIT_EXPECT_EQ(test, ctx->port_asked, 0U);
	KUNIT_EXPECT_PTR_EQ(test, ctx->port.owner, NULL);
	KUNIT_EXPECT_PTR_EQ(test, dcp->active_typec_route, NULL);
	KUNIT_EXPECT_FALSE(test, ctx->port.sleep_held || ctx->port.applied_valid);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(ctx->con.connected));
}

/* T8152: the suspend failed, so the port controller has not slept and has nothing to add. */
static void dcp_s2r_t8152_typec_failed_suspend(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_typec_setup(test);

	ctx->register_ret = -ENOSPC;
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(ctx->dcp), -ENOSPC);
	dcp_s2r_test_t8152_resumed(test, ctx);
	dcp_s2r_test_link(test, ctx, 1);
	KUNIT_EXPECT_EQ(test, ctx->port_asked, 0U);
	KUNIT_EXPECT_EQ(test, ctx->typec_connects, 1U);
	dcp_s2r_test_t8152_plug(test, ctx);
}

/*
 * T8152: a display behind a Thunderbolt tunnel is released for the sleep, and its router hands
 * it back. Neither the link work nor DRM waits for that.
 */
static void dcp_s2r_t8152_tunnel(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_typec_setup(test);
	struct apple_dcp *dcp = ctx->dcp;

	ctx->route.tunnel = true;
	dcp->dptxport[0].connected = false;
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	KUNIT_EXPECT_PTR_EQ(test, dcp->active_typec_route, NULL);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking));
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
	dcp_s2r_test_link(test, ctx, 1);
	KUNIT_EXPECT_EQ(test, ctx->port_asked, 0U);
	KUNIT_EXPECT_EQ(test, ctx->typec_connects, 0U);
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking));
	dcp_s2r_test_t8152_held(test, ctx, false);
}

/*
 * T8152: the HDMI port's processor drives a display on a USB-C port. That is where it is
 * connected again. A tunnel stays with it over the sleep, and so does not count as on its way.
 */
static void dcp_s2r_test_t8152_hybrid(struct kunit *test, bool tunnel)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hybrid_setup(test);
	struct apple_dcp *dcp = ctx->dcp;

	ctx->route.tunnel = tunnel;
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	KUNIT_EXPECT_EQ(test, READ_ONCE(dcp->ext_relinking), !tunnel);
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
	dcp_s2r_test_link(test, ctx, 1);
	KUNIT_EXPECT_PTR_EQ(test, dcp->active_typec_route, &ctx->route);
	KUNIT_EXPECT_EQ(test, ctx->port_asked, !tunnel);
	KUNIT_EXPECT_EQ(test, ctx->typec_connects, !tunnel);
	KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, 0U);
	KUNIT_EXPECT_EQ(test, READ_ONCE(dcp->ext_plug_wait), !tunnel);
	dcp_s2r_test_t8152_held(test, ctx, false);
	if (!tunnel)
		dcp_s2r_test_t8152_plug(test, ctx);
}

static void dcp_s2r_t8152_hybrid_direct(struct kunit *test)
{
	dcp_s2r_test_t8152_hybrid(test, false);
}

static void dcp_s2r_t8152_hybrid_tunnel(struct kunit *test)
{
	dcp_s2r_test_t8152_hybrid(test, true);
}

/* T8152: there was no display before the sleep. One that came meanwhile is a new display. */
static void dcp_s2r_t8152_no_display(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hdmi_setup(test);
	struct apple_dcp *dcp = ctx->dcp;
	unsigned int comes;

	ctx->con.connected = false;
	dcp->dptxport[0].connected = false;
	for (comes = 0; comes < 2; comes++) {
		ctx->hdmi_lines[DCP_S2R_TEST_HDMI_HPD] = 0;
		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking));
		ctx->hdmi_lines[DCP_S2R_TEST_HDMI_HPD] = comes;
		KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
		dcp_s2r_test_link(test, ctx, comes + 1);
		KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, comes);
		KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_plug_wait));
		KUNIT_EXPECT_FALSE(test, delayed_work_pending(&dcp->ext_plug_wq));
		dcp_s2r_test_t8152_held(test, ctx, false);
	}
}

/* HDMI's link takes its time. The one on USB-C is set up, used and taken down meanwhile. */
static void dcp_s2r_t8152_two_links(struct kunit *test)
{
	struct dcp_s2r_test_ctx *hdmi = dcp_s2r_t8152_hdmi_setup(test);
	struct dcp_s2r_test_ctx *typec;

	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(hdmi->dcp), 0);
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(hdmi->dcp, true), 0);
	hdmi->connect_blocks = true;
	complete(&hdmi->link_go);
	wait_for_completion(&hdmi->connecting);

	typec = dcp_s2r_t8152_typec_setup(test);
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(typec->dcp), 0);
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(typec->dcp, true), 0);
	dcp_s2r_test_link(test, typec, 1);
	KUNIT_EXPECT_EQ(test, typec->typec_connects, 1U);
	dcp_s2r_test_t8152_plug(test, typec);
	KUNIT_EXPECT_EQ(test, dcp_poweron(to_platform_device(typec->dcp->dev)), 0);
	KUNIT_EXPECT_EQ(test, typec->powerons, 1U);

	/* Nothing of it has reached the other display. */
	KUNIT_EXPECT_TRUE(test, work_busy(&hdmi->dcp->ext_link_work));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(hdmi->dcp->ext_relinking));
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(typec->dcp), 0);
	KUNIT_EXPECT_EQ(test, hdmi->powerons, 0U);
	complete(&hdmi->connect_go);
	flush_work(&hdmi->dcp->ext_link_work);
	KUNIT_EXPECT_EQ(test, hdmi->hdmi_connects, 1U);
	dcp_s2r_test_t8152_plug(test, hdmi);
}

/* T8152: an unbind waits for the link work too, and leaves nothing that still comes. */
static void dcp_s2r_t8152_unbind(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hdmi_setup(test);
	struct apple_dcp *dcp = ctx->dcp;

	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
	schedule_delayed_work(&ctx->link_release, msecs_to_jiffies(30));
	/* The rest of the unbind is not for this fixture. */
	WRITE_ONCE(dcp->ext_dead, true);
	dcp_comp_unbind(dcp->dev, NULL, NULL);
	KUNIT_EXPECT_FALSE(test, work_busy(&dcp->ext_link_work));
	KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, 1U);
	KUNIT_EXPECT_FALSE(test, delayed_work_pending(&dcp->ext_plug_wq));
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking) || READ_ONCE(dcp->ext_plug_wait));
}

#ifdef CONFIG_HIBERNATION
/* T8152: a hibernation leaves the link alone. It only waits for one that is being set up. */
static void dcp_s2r_t8152_hibernation(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_hdmi_setup(test);
	struct apple_dcp *dcp = ctx->dcp;

	KUNIT_ASSERT_EQ(test, dcp_platform_freeze(dcp->dev), 0);
	KUNIT_ASSERT_EQ(test, dcp_platform_thaw(dcp->dev), 0);
	KUNIT_EXPECT_EQ(test, ctx->links, 0U);
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->dptxport[0].connected));
	KUNIT_EXPECT_TRUE(test, READ_ONCE(dcp->mode_state.valid));
	KUNIT_EXPECT_FALSE(test, READ_ONCE(dcp->ext_relinking) || dcp->t8152_link_down);

	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_suspend(dcp), 0);
	KUNIT_ASSERT_EQ(test, dcp_s2r_test_deep_resume(dcp, true), 0);
	schedule_delayed_work(&ctx->link_release, msecs_to_jiffies(30));
	KUNIT_ASSERT_EQ(test, dcp_platform_freeze(dcp->dev), 0);
	KUNIT_EXPECT_FALSE(test, work_busy(&dcp->ext_link_work));
	KUNIT_EXPECT_EQ(test, ctx->hdmi_connects, 1U);
	KUNIT_ASSERT_EQ(test, dcp_platform_thaw(dcp->dev), 0);
	dcp_s2r_test_t8152_plug(test, ctx);
}
#endif

/* T8152: right before the commit, a firmware that could not idle there refuses the sleep. */
static void dcp_s2r_t8152_last_check(struct kunit *test)
{
	struct dcp_s2r_test_ctx *ctx = dcp_s2r_t8152_setup(test, &apple_dcp_hw_t8152_dcpext,
							   "apple,t8152-dcpext");
	struct apple_dcp *dcp = ctx->dcp;

	KUNIT_EXPECT_EQ(test, dcp_t8152_commit_check(dcp), 0);
	WRITE_ONCE(dcp->crashed, true);
	KUNIT_EXPECT_EQ(test, dcp_t8152_commit_check(dcp), -EBUSY);
	WRITE_ONCE(dcp->crashed, false);
	dcp->ch_cb.depth = 1;
	KUNIT_EXPECT_EQ(test, dcp_t8152_commit_check(dcp), -EBUSY);
	dcp->ch_cb.depth = 0;
	KUNIT_EXPECT_EQ(test, dcp_t8152_commit_check(dcp), 0);
}
#endif

static struct kunit_case dcp_s2r_cases[] = {
	KUNIT_CASE(dcp_s2r_t6020_gated_by_sleep_tested),
	KUNIT_CASE(dcp_s2r_south_pmgr_layout),
	KUNIT_CASE(dcp_s2r_t6000_dcpext_sleep_13_5),
	KUNIT_CASE(dcp_s2r_t6000_layout),
	KUNIT_CASE(dcp_s2r_pipe_off_since_start),
	KUNIT_CASE(dcp_s2r_t8103_13_5_layout),
	KUNIT_CASE(dcp_s2r_t8112_13_5_layout),
	KUNIT_CASE(dcp_s2r_t8103_13_5_resume_order),
	KUNIT_CASE(dcp_s2r_t8103_13_5_resume_dart_fail),
	KUNIT_CASE(dcp_s2r_t8103_13_5_suspend_missing_dcp_dart),
	KUNIT_CASE(dcp_s2r_t8103_13_5_resume_missing_dcp_dart),
	KUNIT_CASE(dcp_s2r_t8103_13_5_dpms_capable),
	KUNIT_CASE(dcp_s2r_t8103_13_5_dpms_off_on_order),
	KUNIT_CASE(dcp_s2r_t8103_13_5_dpms_off_unwind),
	KUNIT_CASE(dcp_s2r_t8103_13_5_dpms_on_wake_fail),
#ifdef CONFIG_PM_SLEEP
	KUNIT_CASE(dcp_s2r_t8103_13_5_dpms_sleep_guards),
#endif
	KUNIT_CASE(dcp_s2r_t8103_13_5_dpms_unbind),
	KUNIT_CASE(dcp_s2r_t8103_dcpext_wake_order),
	KUNIT_CASE(dcp_s2r_t8140_dcpext_wake_order),
	KUNIT_CASE(dcp_s2r_t8103_warm_restart_wake_order),
	KUNIT_CASE(dcp_s2r_t8142_dcpext_wake_resets_opaque_x),
	KUNIT_CASE(dcp_s2r_t8142_dcpext_stop_rearms_hpd_ready),
	KUNIT_CASE(dcp_s2r_t8142_dcpext_dpms_off_on),
#if IS_ENABLED(CONFIG_GPIOLIB) && defined(CONFIG_SUSPEND)
	KUNIT_CASE(dcp_s2r_t8152_converter_off_in_sleep),
	KUNIT_CASE(dcp_s2r_t8152_refused_sleep),
	KUNIT_CASE(dcp_s2r_t8152_failed_suspend),
	KUNIT_CASE(dcp_s2r_t8152_crashed_before_commit),
	KUNIT_CASE(dcp_s2r_t8152_restart_failed),
	KUNIT_CASE(dcp_s2r_t8152_crashed_before_link),
	KUNIT_CASE(dcp_s2r_t8152_hdmi_not_released),
	KUNIT_CASE(dcp_s2r_t8152_hybrid_not_released),
	KUNIT_CASE(dcp_s2r_t8152_typec_not_released),
	KUNIT_CASE(dcp_s2r_t8152_hdmi_crtc_on),
	KUNIT_CASE(dcp_s2r_t8152_hybrid_crtc_on),
	KUNIT_CASE(dcp_s2r_t8152_typec_crtc_on),
	KUNIT_CASE(dcp_s2r_t8152_hdmi_left),
	KUNIT_CASE(dcp_s2r_t8152_hybrid_left),
	KUNIT_CASE(dcp_s2r_t8152_typec_left),
	KUNIT_CASE(dcp_s2r_relinking_crtc_elsewhere),
	KUNIT_CASE(dcp_s2r_t8152_early_plug),
	KUNIT_CASE(dcp_s2r_t8152_no_plug),
	KUNIT_CASE(dcp_s2r_t8152_no_display),
	KUNIT_CASE(dcp_s2r_t8152_next_sleep),
	KUNIT_CASE(dcp_s2r_t8152_hdmi_dark_wake),
	KUNIT_CASE(dcp_s2r_t8152_typec_dark_wake),
	KUNIT_CASE(dcp_s2r_t8152_hdmi_dark_wake_failed),
	KUNIT_CASE(dcp_s2r_t8152_typec_dark_wake_failed),
	KUNIT_CASE(dcp_s2r_t8152_hybrid_direct),
	KUNIT_CASE(dcp_s2r_t8152_hybrid_tunnel),
	KUNIT_CASE(dcp_s2r_t8152_typec_port),
	KUNIT_CASE(dcp_s2r_t8152_hybrid_overdue),
	KUNIT_CASE(dcp_s2r_t8152_typec_overdue),
	KUNIT_CASE(dcp_s2r_t8152_plug_at_limit),
	KUNIT_CASE(dcp_s2r_t8152_typec_port_freed),
	KUNIT_CASE(dcp_s2r_t8152_typec_failed_suspend),
	KUNIT_CASE(dcp_s2r_t8152_tunnel),
	KUNIT_CASE(dcp_s2r_t8152_two_links),
	KUNIT_CASE(dcp_s2r_t8152_unbind),
#ifdef CONFIG_HIBERNATION
	KUNIT_CASE(dcp_s2r_t8152_hibernation),
#endif
	KUNIT_CASE(dcp_s2r_t8152_last_check),
#endif
	KUNIT_CASE(dcp_s2r_t8140_retained_ext_stop_unchanged),
	KUNIT_CASE(dcp_s2r_quiesce_refused_idle_no_retry),
	KUNIT_CASE(dcp_s2r_quiesce_crashed_idle_skips_undo),
	KUNIT_CASE(dcp_s2r_quiesce_idle_success),
	KUNIT_CASE(dcp_s2r_quiesce_late_power_off_continues),
	KUNIT_CASE(dcp_s2r_quiesce_late_power_off_no_d572),
	KUNIT_CASE(dcp_s2r_quiesce_power_off_crashed_no_wait),
	KUNIT_CASE(dcp_s2r_quiesce_late_power_off_call_pending),
	KUNIT_CASE(dcp_s2r_quiesce_power_off_on_time),
	KUNIT_CASE(dcp_s2r_remove_unregisters_pm_notifiers),
#ifdef CONFIG_HIBERNATION
	KUNIT_CASE(dcp_hib_restore_prepare_pm_notify),
	KUNIT_CASE(dcp_hib_t8103_13_5_can_restart_and_freeze),
	KUNIT_CASE(dcp_hib_t8112_13_5_can_restart_and_freeze),
	KUNIT_CASE(dcp_hib_release_memdescs_unmaps_piodma),
#endif
	{}
};

static struct kunit_suite dcp_s2r_suite = {
	.name = "apple-dcp-s2r",
	.test_cases = dcp_s2r_cases,
};

kunit_test_suite(dcp_s2r_suite);
