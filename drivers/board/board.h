/*
 * The board this kernel runs on, as data.
 *
 * One kernel serves every board. Which one it is, the loader says (/chosen/darwin-board); what that
 * board has and where, the repository's arch/arm64/boot/dts/NAME/board.dts and soc.dtsi say, and
 * tools/boards.py turns them into the table of board_table.h. A driver asks here instead of
 * carrying its own list of phones:
 *
 *	const struct hakios_board *board = hakios_board();
 *
 *	if (!hakios_board_has(HAKIOS_HAS_CPUFREQ_EPSS)) {
 *		return;                 // this board has no such thing (or is not known at all)
 *	}
 *	base = ml_io_map(board->cpufreq.epss, board->cpufreq.epss_domain_size);
 *
 * A board that is not in the table (a new port's first boots, a loader that names none) gets NULL and
 * no feature: nothing of a phone is touched on a machine that was not described. Adding a device is a
 * directory under arch/arm64/boot/dts/ (Documentation/porting.md), not a change to the drivers.
 *
 * Compiled by the host tests as well (workbench/), so nothing of the kernel's is included here.
 */
#ifndef _HAKIOS_BOARD_H
#define _HAKIOS_BOARD_H

#include <stdbool.h>
#include <stdint.h>

/*
 * What a board can have a driver started for. The names in board.dts's `features` are these in
 * lower case with dashes ("cpufreq-epss"); tools/boards.py reads this list, so a new one is added
 * here and nowhere else.
 */
enum {
	HAKIOS_HAS_CPUFREQ_EPSS = 1u << 0,      /* CPU frequency through Qualcomm's EPSS (bsd/dev/board/cpufreq.c) */
	HAKIOS_HAS_DDR_RPMH     = 1u << 1,      /* memory bandwidth votes through RPMh (board/ddr.c) */
	HAKIOS_HAS_BATTERY_UEFI = 1u << 2,      /* the battery as the firmware reports it to the loader (board/battery.c) */
	HAKIOS_HAS_BUTTONS_PMIC = 1u << 3,      /* power and volume keys on the PMIC, through the SPMI arbiter (board/buttons.c) */
	HAKIOS_HAS_ADSP         = 1u << 4,      /* the audio DSP: sound, and the battery manager behind it (board/adsp.c) */
	HAKIOS_HAS_DISPLAY_SCAN = 1u << 13,     /* a command-mode panel whose readout is followed on the DSI interface's
	                                         * counters, for frames without tearing (board/adreno.c, fb_scan) */
	HAKIOS_HAS_VIRTIO       = 1u << 15,     /* an emulator's virtio devices on its MMIO transport: network, tablet
	                                         * and keyboard (board/virtio_net.c, board/virtio_input.c) */
	HAKIOS_HAS_GPU_A660     = 1u << 14,     /* an Adreno of the A660 family behind a GMU; what differs from one to
	                                         * the next is the board's gpu { } (board/adreno.c, gpu=1) */
	/*
	 * Drivers of one part, wired the way one phone has it (the pins, the bus, the chip): a board lists
	 * one only if it has that part wired that way. Asked for on any other board, the driver says so and
	 * does nothing, rather than write to another phone's pins.
	 */
	HAKIOS_HAS_TOUCH_GOODIX    = 1u << 5,   /* Goodix GT9916 or FocalTech FT3680 on SPI, wired as touch { } says (board/goodix.c) */
	HAKIOS_HAS_TOUCH_FT3658U   = 1u << 6,   /* FocalTech FT3658U on SPI, wired as touch { } says (board/fts.c) */
	HAKIOS_HAS_SPEAKER_AW88261 = 1u << 7,   /* two Awinic AW88261 amplifiers on I2C (board/speaker.c, board/sound.c) */
	HAKIOS_HAS_SPEAKER_WSA88XX = 1u << 27,  /* WSA-macro SoundWire speaker amplifiers (board/speaker.c, WSA section) */
	HAKIOS_HAS_HAPTIC_AW86927  = 1u << 8,   /* an Awinic AW86927 vibration motor driver (board/haptic.c) */
	HAKIOS_HAS_TORCH_PM8350C   = 1u << 9,   /* the flash LED module of a PM8350C (board/torch.c) */
	HAKIOS_HAS_VIBRATOR_PM6150 = 1u << 28,  /* the vibrator LDO of a PM6150 (board/vibrator.c) */
	HAKIOS_HAS_TYPEC_PM6150    = 1u << 29,  /* the USB Type-C controller of a PM6150 (board/typec.c) */
	HAKIOS_HAS_CAMERA_SM7325   = 1u << 10,  /* cameras on an SM7325's camera blocks, powered by a PM8008, wired as
	                                         * the board's camera { } says (board/camera.c) */
	HAKIOS_HAS_WIFI_WCN6750    = 1u << 11,  /* a WCN6750 radio on the SoC's own Wi-Fi DSP (board/wifi.c) */
	HAKIOS_HAS_WIFI_WCN3990    = 1u << 24,  /* a WCN3990 radio on SNOC (board/wifi.c has no driver for it yet) */
	HAKIOS_HAS_PANEL_S6E3FA9   = 1u << 25,  /* a Samsung S6E3FA9 AMOLED panel, wired and powered as panel { } says
	                                         * (no panel driver yet: the section is recorded, look-only) */
	HAKIOS_HAS_MIC_WCD938X     = 1u << 12,  /* the microphones on a WCD938x codec, through the audio DSP (board/mic.c) */
	HAKIOS_HAS_BLUETOOTH_WCN_UART = 1u << 17, /* Qualcomm Bluetooth over a GENI UART (board/bt_uart.c) */
	HAKIOS_HAS_MODEM_SM7325    = 1u << 18,  /* an SM7325's modem, its packet engine and the SIM as this phone has them
	                                         * (board/mpss.c, board/ipa.c, board/nas.c, board/cell.c) */
	HAKIOS_HAS_MODEM_SM7150    = 1u << 26,  /* an SM7150's modem, started and linked the same way (board/mpss.c:
	                                         * sdmmagpie addresses and APCS doorbells there) */
	HAKIOS_HAS_IMU_LSM6DSO     = 1u << 19,  /* an ST LSM6DSO accelerometer on I2C, wired and mounted as the board's
	                                         * imu { } says: the phone's orientation (board/imu.c) */
	HAKIOS_HAS_IMU_BMI160      = 1u << 20,  /* ... or a Bosch BMI160 there instead: the same imu { }, the same driver; a
	                                         * board lists one of the two */
	HAKIOS_HAS_TOUCH_FT5X06    = 1u << 21,  /* a FocalTech controller of the FT5x06 register family (FT5x06, FT5x46,
	                                         * FT6x36 ...) on I2C, wired as touch-i2c { } says (board/ft5x06.c) */
	HAKIOS_HAS_TOUCH_SEC_TS    = 1u << 23,  /* a Samsung SEC Y771 ("sec,sec_ts") on I2C, wired as touch-i2c { } says
	                                         * (board/sec_ts.c) */
	HAKIOS_HAS_BLUETOOTH_WCN6750 = 1u << 22, /* a WCN6750's Bluetooth on serial engine 7 of the first QUP, BT_EN on pin 85,
	                                         * as redwood has it (board/bt_wcn6750.c, board/bt_host.c) */
	HAKIOS_HAS_CPUFREQ_SCMI = 1u << 16,     /* CPU performance queries via SCMI */
};

/* how the panel's light is set (bsd/dev/board/backlight.c) */
enum {
	HAKIOS_BACKLIGHT_NONE = 0,
	HAKIOS_BACKLIGHT_DCS  = 1,              /* MIPI DCS 0x51 through the SoC's DSI controller */
	HAKIOS_BACKLIGHT_SOFT = 2,              /* the display driver darkens the picture */
};

/* how a camera sensor's supply is switched (board: sensor@N { } vana, vdig, vio) */
enum {
	HAKIOS_SUPPLY_NONE = 0,                 /* not switched: always on, or not there */
	HAKIOS_SUPPLY_LDO  = 1,                 /* "ldoN MVmV": a regulator of the sensors' PMIC (a PM8008's LDO1 to LDO7), at a set point */
	HAKIOS_SUPPLY_S2MPB03 = 3,              /* "s2mN MVmV": LDO N of the sensors' S2MPB03, at a fixed set point (board/s2mpb03.c) */
	HAKIOS_SUPPLY_GPIO = 2,                 /* "gpioN MVmV USus": a fixed regulator that a pin of the SoC switches */
};

#define HAKIOS_CPU_GROUPS       4               /* groups of cores with a clock of their own, at most */
#define HAKIOS_TSENS_MAX        8               /* TSENS controllers of a SoC, at most (SM8845 has seven) */
#define HAKIOS_CAMERA_CLOCKS    8               /* MCLKs, and CSI receivers, of a SoC's camera, at most */

/* the layouts of the cores' frequency hardware (soc: cpufreq { block }; board/cpufreq_hw.h) */
enum {
	HAKIOS_CPUFREQ_EPSS = 0,                /* "epss" (the default): SM8350, SM7325, SC7280 and every chip after */
	HAKIOS_CPUFREQ_OSM  = 1,                /* "osm": the OSM's firmware of the SDM845 to the SM8250 */
};

struct hakios_board {
	const char *name;                       /* /chosen/darwin-board */
	const char *description;
	const char *soc;
	uint32_t features;                      /* HAKIOS_HAS_* */

	/* the clocks the display block's registers need (soc: clocks { }) */
	struct {
		uint32_t gcc, gcc_disp_ahb_cbcr;
		uint32_t dispcc, dispcc_mdss_gdscr, dispcc_mdss_ahb_cbcr;
		uint32_t dispcc_mdss_pclk0_cbcr, dispcc_mdss_mdp_cbcr;
		uint32_t dispcc_mdss_byte0_cbcr, dispcc_mdss_byte0_intf_cbcr, dispcc_mdss_esc0_cbcr;
		uint32_t dispcc_mdss_byte0_src, dispcc_mdss_byte0_div, dispcc_mdss_pclk0_src, dispcc_mdss_esc0_src;  /* only looked at (display_probe=1); 0: not known */
	} clocks;

	/* the display controller (soc: display { }) */
	struct {
		uint32_t intf;                  /* the interface the panel hangs on (INTF_*): its timing and counters */
		/* the source pipe the firmware left scanning out its framebuffer (an SSPP: its SRC0_ADDR is where the frame
		 * is fetched from), the control path whose flush makes a new address take at the next refresh (CTL_FLUSH, the
		 * pipe's bit), and the length of the firmware's reservation the framebuffer begins (board: screen
		 * flip-region): room for frames shown by address. 0: not known, frames are written into the one buffer */
		uint32_t scanout_pipe, ctl0;
		uint32_t scanout_flush_bit;
		uint32_t intf_flush_bit;        /* the interface's bit in CTL_INTF_FLUSH; only used when flipping is armed */
		uint32_t flip_region;
		uint32_t dsi0_phy0, dsi0_pll0;
	} display;

	/* the panel's light (board: backlight { }; soc: display { }) */
	struct {
		uint8_t type;                   /* HAKIOS_BACKLIGHT_* */
		uint8_t video_mode;             /* a video-mode panel: commands go between frames */
		uint8_t bytes;                  /* DCS 0x51 takes 1 or 2 bytes */
		uint8_t lsb_first;              /* (2 bytes) least significant first */
		uint32_t dsi;                   /* the DSI controller's registers */
		uint32_t raw_min, raw_max;      /* the panel's numbers for the lowest and highest brightness */
		uint32_t raw_restore;           /* what the panel is left at for the loader */
	} backlight;

	/* the Adreno's blocks (soc: adreno { }); what differs from one phone to the next is gpu { } below */
	struct {
		uint32_t gpu, gmu, gpucc, cx_misc, rscc, smmu, pdc;
		uint32_t qfprom;                /* the fuses, where the speed and gaming bins are */
		uint32_t tsens;                 /* the TSENS controller with the GPU's two sensors; 0: not read */
		uint32_t pdc_seq;               /* the PDC sequencer-memory window ("kgsl_gmu_pdc_seq"); 0: GEN1 PDC program skipped */
	} adreno;

	/* the GPU (board: gpu { }) */
	struct {
		const char *model;              /* "Adreno 642" */
		const char *firmware;           /* the small image's directory with a660_gmu.bin, a660_sqe.fw, a660_zap.* */
		const char *gmu_name, *sqe_name; uint8_t gmu_legacy;        /* NULL: a660 defaults; legacy GMU: a618_gmu.bin then a630_gmu.bin, flat <=0x8000 to ITCM */
		const char *alt_model;          /* what the parts with the speed bins alt_bins are sold as; NULL: none */
		uint32_t alt_bins[2];
		uint32_t chip_id, gmem_bytes;
		uint32_t primitive_fifo, hang_cycles, uche_cmdq_config;         /* register values; 0: left alone */
		uint32_t speed_fuse, gaming_fuse;       /* where in the fuses the speed and gaming bins are */
		uint32_t highest_bank_bit;
		uint32_t gcc_debug_gpucc;       /* the GPU clock controller's place in GCC's debug multiplexer */
		const char *zap_header_name, *zap_segment_name; /* NULL: a660_zap.mdt / a660_zap.b02 */
		uint32_t zap_memory, zap_memory_size;           /* 0: 0x8b71a000 / 0x2000 (the 642 phone) */
		uint8_t zap_must_authenticate;  /* stop when TrustZone does not confirm the zap shader */
	uint32_t gmu_irqs[2];       /* dt SPI numbers (interrupts: kgsl_hfi_irq, kgsl_gmu_irq); 0, 0: no IRQ, polling */
		uint8_t speed_count, default_speed;     /* how many of speeds_khz; the one to run at, counted from 1 */
		uint32_t speeds_khz[5], speed_levels[5];        /* the core clock's steps and their supply levels */
	} gpu;

	/* the PMICs' bus (soc: spmi { }): the blocks of the SPMI arbiter this system reads and writes through */
	struct {
		uint32_t core, cnfg, observer;
		uint32_t channel_map;           /* version 8: the table of channels; 0: versions 5 and 7 (in core) */
		uint32_t channels;              /* writes; 0: not given, and nothing here writes to a PMIC */
		uint32_t ee;                    /* who this system is to the arbiter (the device tree's qcom,ee) */
		uint32_t bus;                   /* version 7: which of the arbiter's two buses (qcom,bus-id); cnfg is that bus's */
	} spmi;

	/* the SoC's own pins (soc: pins { }) */
	struct {
		uint32_t tlmm;                  /* where GPIO 0's registers are; GPIO n's are 0x1000 n further */
	} pins;

	/* the SMMU that stands between the SoC's devices and memory (soc: smmu { }); the GPU has its own (adreno { }) */
	struct {
		uint32_t apps;
		/* the streams parts' DMA comes in on: ID and mask (the device tree's iommus); 0, 0: not said */
		uint16_t audio_stream[2], wifi_stream[2], camera_stream[2];
	} smmu;

	/* the camera subsystem's blocks (soc: camera { }) */
	struct {
		uint32_t camcc;                 /* its clock controller */
		uint32_t ife, csid;             /* the image front end the sensors' data goes through, and its CSI decoder */
		uint32_t csiphy;                /* the first CSI receiver; the others follow, 0x2000 apart */
		uint32_t cci;                   /* the CCI engine, CCI0 (0: the SoC file does not say) */
		/* where the clock controller has what the driver switches: offsets in camcc, as Linux's
		 * camcc-CODENAME.c has them (a GDSC's register, a PLL's first, an RCG's command register, a branch's) */
		uint32_t top_gdsc, pll0, pll2;
		/* how the PLLs are configured (camcc-CODENAME.c's cam_cc_pllN_config): PLL0's L, CAL_L, alpha, config
		 * (three words), user (three words); PLL2's L, config (three words), user. And which source of an
		 * RCG each output is: PLL0's even and odd ones, PLL2's early one (the parent maps' positions) */
		uint32_t pll0_config[9], pll2_config[5];
		uint8_t pll0_even_source, pll0_odd_source, pll2_source;
		uint8_t mclk_count, csiphy_count;
		uint32_t mclk_rcg[HAKIOS_CAMERA_CLOCKS], mclk_branch[HAKIOS_CAMERA_CLOCKS];
		uint32_t csiphy_branch[HAKIOS_CAMERA_CLOCKS], csiphy_timer_rcg[HAKIOS_CAMERA_CLOCKS],
		    csiphy_timer_branch[HAKIOS_CAMERA_CLOCKS];
		uint32_t slow_ahb_rcg, camnoc_axi_rcg, cphy_rx_rcg, ife_csid_rcg, ife_rcg;
		uint32_t cpas_ahb_branch, camnoc_axi_branch, ife_csid_branch, ife_cphy_rx_branch, ife_branch;
		/* ... and in the global clock controller (clocks { } gcc): the camera's bus and crystal clocks */
		uint32_t gcc_ahb_branch, gcc_xo_branch, gcc_hf_axi_branch, gcc_sf_axi_branch;
	} camera;

	/* the low-power audio subsystem's blocks the microphones' path goes through (soc: lpass { }) */
	struct {
		uint32_t tx_macro, va_macro;    /* the codec macros for capture */
		uint32_t rx_macro, wsa_macro;   /* the codec macros for playback (0: the SoC file does not say) */
		uint32_t tx_swr, tx_swr_hctl;   /* the SoundWire master of the capture side, and its hardware control register */
		uint32_t wsa_swr, wsa_swr_hctl; /* the WSA SoundWire master (swr0), and its hardware control register */
		uint8_t swr_wsa_pins[2];        /* the WSA SoundWire's TLMM pins: its clock, then its data */
		uint8_t swr_wsa_function[2];    /* ... each one's function on those pins (0: not measured) */
		uint32_t lpi, lpi_slew;         /* the subsystem's own pins, and their slew rates */
		uint32_t lpi_slew2;            /* optional (soc lpass): the second slew register (pins >= 16); 0 = lpi_slew + 4 */
		uint8_t swr_tx_pin_count;
		uint8_t swr_tx_pins[4];         /* the TX SoundWire's pins among them: its clock, then its data lines */
		uint8_t swr_tx_slew[4];         /* ... each one's field (two bits) in the slew register */
		uint8_t swr_tx_function[4];    /* ... each one's function on its LPASS pin (0: mic.c legacy states) */
		uint8_t swr_rx_pin_count;
		uint8_t swr_rx_pins[4];         /* the RX SoundWire's pins among them: its clock, then its data lines */
		uint8_t swr_rx_slew[4];         /* ... each one's field (two bits) in the slew register */
		uint8_t swr_rx_function[4];     /* ... each one's function on its LPASS pin (0: the RX pins are skipped) */
		uint32_t afe_vote_macro, afe_vote_dcodec;      /* optional (soc lpass): AFE vote blocks; 0 = mic.c defaults 3, 4 */
		uint32_t afe_clk_tx_core, afe_clk_tx_npl, afe_clk_hz; /* optional: AFE clock ids/rate; 0 = defaults 0x30c, 0x30d, 19200000 */
		uint32_t afe_clk_rx_core, afe_clk_rx_npl; /* optional: RX macro AFE clock ids; 0 = speaker.c defaults 0x30e, 0x30f */
	} lpass;

	/* the way to the SoC's other processors (soc: ipc { }) */
	struct {
		uint32_t aoss;                  /* the always-on processor's mailbox (QMP) */
		uint32_t ipcc;                  /* the block the processors ring each other through */
		uint32_t smem, smem_size;       /* the memory they share, as the boot loader laid it out */
		uint32_t smem_lock;             /* the hardware lock that guards its allocations */
	} ipc;

	/* RPMh (soc: rpmh { }): the command database the firmware left, and this system's sequencer */
	struct {
		uint32_t cmd_db, cmd_db_size;
		uint32_t rsc, tcs_offset;       /* the application processor's "drv-2"; where its slot sets begin */
		/* ponytail: board-data addresses for named resources, asked only while cmd_db == 0 (no blob
		 * base harvested); a NULL name is an empty slot. Blob first when its base is known. */
		const char *fallback_name[18];
		uint32_t fallback_addr[18];
		/* per-slot level lists for rail resources (gfx.lvl/cx.lvl/mx.lvl), from the same
		 * command-database data; 0 count: address only (the regulator fallback above).
		 * ponytail: 18 slots; raise here and in tools/boards.py together when a board outgrows it. */
		uint16_t fallback_levels[18][16];
		uint8_t fallback_level_count[18];
	} rpmh;

	/* the keys on the PMICs (board: buttons { }); a peripheral is slave << 8 | the high byte of its registers */
	struct {
		uint16_t pon;                   /* the power-on block: power, and volume down on its RESIN_N */
		uint16_t volume_up;             /* the GPIO volume up pulls low */
		const char *pon_name, *volume_up_name;  /* for the log: "GPIO6 of the PM8350" */
	} buttons;

	/* the PMIC's real-time clock (board: rtc { }); a peripheral as in buttons { }. 0: the board names none, nothing is read */
	struct {
		uint16_t peripheral;            /* its RTC_RW block: the seconds counter and its control register */
		const char *name;               /* for the log: "the PMK8350's RTC" */
	} rtc;

	/* the vibration motor's chip (board: haptic { }): which of the SoC's pins it is on, and this motor's calibration */
	struct {
		uint8_t sda, scl;               /* its I2C bus's two lines */
		uint8_t reset;                  /* high: the chip runs */
		uint8_t interrupt;              /* low when the chip has something to say (only looked at) */
		uint8_t f0_calibration;         /* what Android's driver found for this motor's resonance (its trim register) */
	} haptic;

	/*
	 * The motion sensor (board: imu { }): an ST LSM6DSO or a Bosch BMI160 (the board's feature says which) on two
	 * of the SoC's pins, and how the chip is turned on the board -- Darwin's axis i is the chip's axis axis[i] times
	 * sign[i] (board/sensor_axes_core.h).
	 */
	struct {
		uint8_t sda, scl;               /* its I2C bus's two lines */
		uint8_t interrupt;              /* its INT1 pin (only looked at: the driver polls) */
		uint8_t address;                /* its I2C address: 0x6a or 0x6b, by how an LSM6DSO's SA0 pin is strapped (a BMI160:
		                                 * 0x68 or 0x69, by its SDO pin) */
		uint8_t full_scale;             /* the accelerometer's range, in g: 2, 4, 8 or 16 */
		uint8_t axis[3];                /* each of Darwin's axes x, y, z is the chip's axis 0, 1 or 2 ... */
		int8_t sign[3];                 /* ... with this sign, +1 or -1 */
	} imu;

	/*
	 * The touch controller's wiring (board: touch { }): the serial engine it is on, that engine's clocks in
	 * the clock controller, its pins and its supplies. One driver for a controller, any wiring.
	 */
	struct {
		uint32_t serial_engine;         /* the SPI engine's registers */
		uint32_t m_ahb_clock, s_ahb_clock, se_clock;    /* offsets in the clock controller: the wrapper's two bus clocks, the engine's own
		                                 * (its rate generator's registers follow it) */
		uint32_t vote_register;         /* the clock controller's register the application processor votes in, as an offset */
		uint8_t vote[5];                /* its bits for: core 2x, core, the two bus clocks, the engine */
		uint8_t data_in, data_out, clock, chip_select;  /* the bus's four pins of the SoC */
		uint8_t interrupt, reset;       /* low: the chip has a report; low: in reset, 0: the board has no reset pin */
		int16_t analog_enable;          /* a pin that switches the chip's analog supply on, -1: none */
		int16_t vendor_pin[2];          /* two straps that say which maker's controller is fitted, -1: none */
		const char *io_supply, *analog_supply;  /* regulators by their names in RPMh's command database; NULL: none */
		uint32_t max_x, max_y;          /* the largest coordinates the controller reports; 0: not said */
	} touch;

	/*
	 * A touch controller on I2C (board: touch-i2c { }): two of the SoC's pins for its bus, driven by hand, its
	 * address there, its interrupt and reset, its supplies and what its reports can say. For the feature
	 * "touch-ft5x06" (board/ft5x06.c).
	 */
	struct {
		uint8_t sda, scl;               /* its I2C bus's two lines */
		uint8_t interrupt, reset;       /* low: the chip has a report; low: in reset */
		uint8_t address;                /* its 7-bit I2C address (the family's is 0x38) */
		uint8_t contacts;               /* how many fingers the chip reports at most: 1 to 10 */
		uint16_t dvdd;                  /* SPMI slave << 8 | the peripheral of the GPIO that switches DVDD, 0: not ours */
		int16_t analog_enable;          /* a pin that switches the chip's analog supply on (high), -1: none */
		const char *io_supply, *analog_supply;  /* regulators by their names in RPMh's command database; NULL: not
		                                 * this driver's to switch (always on, or switched by the pin above) */
		uint16_t analog_mv;             /* what the analog supply is asked for, in millivolts; 0 without one */
		uint32_t max_x, max_y;          /* the largest coordinates the controller reports */
		uint8_t glove;                   /* sec_ts only: set its glove sensing bit at bring-up; 0: untouched */
	} touch_i2c;

	/* Bluetooth H4 wiring (board: bluetooth { }); GCC offsets are explicit, including the RCG. */
	struct {
		uint32_t serial_engine, wrapper;
		uint32_t clocks[3], clock_source, vote_register;
		uint8_t votes[5], uart_pins[4], uart_function, sw_ctrl;
		uint16_t enable_ppid;
		uint8_t supply_count;
		const char *supplies[8], *rf_clock;
		uint16_t supply_mv[8];
		/* the controller's firmware in the small image: its directory (NULL: "fw"), its patch and its configuration
		 * (NULL: none, the controller runs its ROM) */
		const char *firmware, *rampatch, *nvm;
	} bluetooth;

	/* a WCN6750's Bluetooth wired as redwood's (board: bt-wcn6750 { }, feature "bluetooth-wcn6750"): its UART's serial
	 * engine and that engine's QUP wrapper */
	struct {
		uint32_t serial_engine, wrapper;
	} bt_wcn6750;

	/* The NFC controller (soc: nfc { }): SE2's I2C pins, borrowed by hand for a probe
	 * (board/nfc.c), and its control pins; address is the nq node's reg (0x28), the probe also
	 * tries the pn547 node's 0x2b */
	struct {
		uint8_t scl, sda, irq, ven, firm, clkreq, esepwr, pvdd, address;
	} nfc;

	/* The grip sensor (soc: grip { }): an ABOV A96T3X6 SAR MCU on two borrowed I2C pins
	 * (board/grip.c); its irq is a PMIC pin the probe does not read, so it is not carried */
	struct {
		uint8_t scl, sda, address;
		const char *io_supply;          /* regulator by its name in RPMh's command database */
		uint32_t io_mv;                 /* what the supply is asked for, in millivolts */
	} grip;

	/* the speaker's two amplifiers (board: speaker { }): the I2C bus they share and what tells them apart */
	struct {
		uint8_t sda, scl;               /* the bus's two lines, pins of the SoC */
		uint8_t address[2];             /* each one's I2C address; the first plays the sound's slot 0 */
		uint8_t interrupt[2];           /* each one's interrupt pin (only looked at) */
		uint8_t sound_pin[4];           /* the sound's own pins: bit clock, frame sync, data in, data out */
		uint8_t sound_function;         /* which of those pins' functions is the sound's (the SoC's first MI2S: 1) */
		uint8_t tdm;                    /* which of the SoC's TDM interfaces they are on: 0 the primary ... 4 the quinary */
	} speaker;

	/* the WSA amplifiers' shutdown pins (board: speaker-wsa { }): high, the amplifiers run. 0, 0: no section */
	struct {
		uint8_t shutdown[2];
	} speaker_wsa;

	/*
	 * The one partition of the phone's storage a write may reach, the port's own (board: storage { }):
	 * where it begins on the first logical unit, how many blocks of 4096 it has, and the first of them
	 * a write may reach. blocks 0: the board names none, and nothing is ever written. (The loader has
	 * the same from the same file, and the partition's GUIDs besides.)
	 */
	struct {
		uint64_t first_lba, blocks, write_first;
	} storage;

	/* the flashlight's part on the PMIC (board: torch { }); a peripheral as in buttons { } */
	struct {
		uint16_t flash;                 /* the flash LED module */
		uint16_t temp_alarm;            /* that PMIC's temperature alarm, which the driver watches while the light is on */
	} torch;

	/* the vibration motor's LDO on the PMIC (board: vibrator { }); a peripheral as in buttons { } */
	struct {
		uint16_t peripheral;            /* the vibrator LDO */
		uint32_t voltage_uv;            /* qcom,vib-ldo-volt-uv: the burst's voltage, in microvolts */
		bool disable_overdrive;         /* qcom,disable-overdrive: never the 30 ms overdrive bump */
	} vibrator;

	/* the USB Type-C controller on the PMIC (board: typec { }); a peripheral as in buttons { } */
	struct {
		uint16_t peripheral;            /* the typec controller */
	} typec;

	/* the audio DSP (board: adsp { }) */
	struct {
		const char *firmware;           /* the root's directory with the DSP's image (adsp.mdt and its parts) */
		uint32_t memory;                /* where its reserved memory is */
		uint32_t memory_size;           /* how much of it the image may take */
		uint32_t charge_counter_divisor;        /* the battery manager's charge counter, in this many parts of a uAh */
	} adsp;

	/* the microphones' codec (board: mic { }) */
	struct {
		uint8_t wired;                  /* the board gives the section */
		uint8_t codec_reset;            /* the SoC's pin the codec's reset is on */
		uint8_t codec_lpi_reset;        /* optional (board mic): the codec's reset on an LPASS (LPI) pin instead; 0 = codec_reset's TLMM pin */
		uint64_t tx_slave_id;           /* optional (board mic): the TX slave's device id; 0 = mic.c default 0x000d01170223 */
		uint32_t tx_cdc_dma_port;       /* optional: the codec DMA port (TX_CDC_DMA_TX_3); 0 = default 0xb037 */
		uint16_t swr_codec_interval, swr_master_interval; /* optional: SWR port sample intervals at 9.6 MHz; 0 = defaults 3, 7 */
		uint16_t micbias_mv[3];         /* optional (board mic): micbias1/2/3 voltages in mV; 0 = mic.c defaults */
	} mic;

	/* the Wi-Fi radio (board: wifi { }), for the driver's layer under it (board/lx.c) */
	struct {
		uint32_t radio_model;           /* which radio: 0 a WCN6750 on the SoC's own bus, 1 a WCN6855 on PCIe,
		                                 * 2 a WCN3990 on SNOC */
		uint32_t early_pool_mb;         /* memory in one piece kept for the radio's driver from early on; 0: none */
		uint32_t dsp_memory, dsp_memory_size;   /* the Wi-Fi DSP's reserved memory, for a radio on the SoC's own DSP */
		uint32_t msa_memory, msa_memory_size;   /* a WCN3990 on SNOC (radio_model 2): the fixed MSA region its firmware
		                                 * is staged into, not a DSP's memory */
		int16_t pin[3];                 /* the radio's enable, Bluetooth's reset and its sw-ctrl; -1: not said */
		char supply[4][8];              /* RPMh's names of the radio's vdd-cx-mx, 1.8 V, 1.3 V and 3.3ch0 (model 2 only); "": not said */
		const char *board_data, *regdb; /* the radio's board data and regulatory database, in fw-wifi/ */
		const char *ssid, *psk;       /* optional (model 2): the WPA2-PSK network to join, ssid and passphrase in plaintext in the board file; "": open only */
		uint32_t ce_irqs[2];            /* optional (model 2): GIC SPI numbers of the CE1/CE2 interrupt lines (icnss interrupts, DT index order); 0, 0: no IRQ, polling */
		uint8_t sta_ps;				/* optional (model 2): 1 = enable STA power save after vdev-up (ath10k_mac_vif_setup_ps shape); 0: firmware default, no PS cmds */
	} wifi;

	/* the display panel (board: panel { }), for the feature "panel-s6e3fa9": its supplies by their RPMh
	 * names in the order vddio, lab, ibb, vdda ("" for lab/ibb while those two are reached through the
	 * PMIC's LCDB, which no name here fakes), the pins of the SoC its reset and TE are on */
	struct {
		const char *model;              /* "S6E3FA9_AMB667UM06" */
		char supply[4][8];              /* RPMh's names of vddio, lab, ibb, vdda; "": not said (lab, ibb) */
		uint16_t supply_mv[4];          /* what each supply is asked for, in millivolts; 0: not said */
		int16_t vddi_gpio, vddr_gpio;   /* the pins that switch the panel's VDDI and VDDR supplies */
		int16_t reset, te;              /* the panel's reset and TE pins of the SoC */
	} panel;

	/* the cameras as the phone has them wired (board: camera { } and its sensor@N { }) */
	struct {
		uint8_t pmic_sda, pmic_scl;     /* the I2C bus of the PMIC whose regulators feed the sensors (a PM8008) */
		uint16_t pmic_reset;            /* the PMIC GPIO its reset is on: SPMI slave << 8 | the peripheral's high byte;
		                                  * 0 when the sensors' PMIC has no reset pin in SPMI (an S2MPB03: board/s2mpb03.c) */
		uint8_t sensor_count;           /* 0: the board says nothing of its cameras */
		uint8_t test_sensor;            /* which the driver works on by itself (cam=1..4) */
		uint8_t darwin_sensor, darwin_front;  /* Darwin's back camera (cam=5) and its front one (0xff: none) */
		struct hakios_camera_sensor {
			const char *name;               /* "macro", "wide", ...: what cam_sensor= picks it by */
			const char *chip;               /* one of the camera driver's chips */
			uint8_t cci, cci_master;        /* the CCI the sensor is on and which of its two masters ... */
			uint8_t sda, scl;               /* ... and that master's pins */
			uint8_t reset;                  /* the sensor's reset pin */
			uint8_t mclk, mclk_pin;         /* which of camcc's MCLKs it runs on, and that clock's pin */
			uint8_t csiphy;                 /* the CSI receiver its lanes go to */
			uint8_t focus_motor;            /* 1: a DW9800 moves its lens */
			uint8_t upside_down;            /* 1: its pictures are turned half round from the way Darwin has that camera's */
			char focus_supply[8];           /* the motor's supply, by its RPMh name, when it has to be switched on; "": none */
			uint16_t focus_mv;              /* ... and its voltage */
			struct hakios_camera_supply {
				uint8_t kind;           /* HAKIOS_SUPPLY_NONE, _LDO (one of the PMIC's), _GPIO (a pin switches it) */
				uint8_t ldo;            /* _LDO: which */
				uint16_t mv;            /* the set point (for _GPIO: what the switched regulator gives) */
				uint16_t gpio, ramp_us; /* _GPIO: the pin, active high, and how long the regulator takes */
			} vana, vdig, vio;
		} sensors[4];
	} cameras;

	/* CPU frequency (soc: cpufreq { }) */
	struct {
		uint32_t epss, epss_domain_size;        /* the first group's block of registers, and its size: the step to the
		                                         * next group's as well, unless domains says otherwise */
		uint32_t domains[HAKIOS_CPU_GROUPS];    /* each group's block, where they are not one step apart; 0: by the step */
		uint8_t domain_cores[HAKIOS_CPU_GROUPS]; /* how many cores each group has, in the cores' order; 0: no more */
		uint8_t block;                          /* the registers' layout: HAKIOS_CPUFREQ_* (board/cpufreq_hw.h) */
	} cpufreq;

	/* an emulator's virtio devices on its MMIO transports (soc: virtio { }) */
	struct {
		uint32_t mmio;                  /* the first transport; the others follow, 0x200 bytes apart */
		uint32_t transports;
	} virtio;

	/* the USB DWC3 controller (soc: usb { }): its base and window, the two PHYs' bases (recorded for a
	 * PHY driver; the probe does not touch them) and the GCC registers of its clocks, GDSC and core
	 * reset (offsets in GCC, gcc-sm7150.c). 0: not described */
	struct {
		uint32_t dwc3, dwc3_size;
		uint32_t usb2_phy, usb3_phy;
		uint32_t gcc_usb30_gdscr, gcc_usb30_bcr;
		uint32_t gcc_usb30_master_cbcr, gcc_usb30_master_src;
		uint32_t gcc_usb30_mock_cbcr, gcc_usb30_mock_src;
		uint32_t gcc_usb30_sleep_cbcr, gcc_cfg_noc_usb3_cbcr, gcc_aggre_usb3_cbcr;
	} usb;

	/* the SDHCI hosts (soc: sdhci { }): SDCC2, the microSD host, and SDCC1, the eMMC host -- each
	 * its base and window and the GCC registers of its clocks (offsets in GCC, gcc-sm7150.c);
	 * what the drivers do not touch yet -- the
	 * bus width, the host interrupt's SPI number and the card-detect GPIO (TLMM), recorded
	 * for the card driver. 0: not described */
	struct {
		uint32_t sdhc2, sdhc2_size;
		uint32_t sdhc1, sdhc1_size;
		uint32_t gcc_sdcc2_ahb_cbcr, gcc_sdcc2_apps_cbcr, gcc_sdcc2_apps_src;
		uint32_t gcc_sdcc1_ahb_cbcr, gcc_sdcc1_apps_cbcr, gcc_sdcc1_apps_src;
		uint32_t bus_width, hc_irq, cd_gpio;
		const char *io_supply;	/* SDCC2 IO rail RPMh name (sdmmc=7 1.8V switch); 0 = unsourced; sourced fallback ldoc6@0x41700 */
	} sdhci;

	/* CPU performance mailbox (soc: scmi-perf { }). */
	struct {
		uint32_t shmem, mailbox, doorbell;
	} scmi_perf;

	/* temperature (soc: thermal { }; board: thermal { }) */
	struct {
		uint32_t tsens[HAKIOS_TSENS_MAX];       /* the TSENS controllers' readings, 0: none */
		uint32_t floor_mhz[HAKIOS_CPU_GROUPS];  /* the slowest each group of cores is held back to */
	} thermal;
};

/* The board this kernel runs on; NULL when the loader named none, or one the table has not got. */
const struct hakios_board *hakios_board(void);

/* Has this board the feature (one HAKIOS_HAS_*)? Never, on a board that is not known. */
bool hakios_board_has(uint32_t feature);

/*
 * The groups of cores with a clock of their own (soc: cpufreq { } domain_cores): how many there are, and
 * which one a core is in, by its number among the cores (0 up; -1 when the board does not say).
 */
unsigned hakios_board_cpu_groups(void);
int hakios_board_cpu_group_of(unsigned core);

/* The table itself (board_table.h), for who wants to list it. */
extern const struct hakios_board hakios_boards[];
extern const unsigned hakios_board_count;
extern const char *const hakios_feature_names[];        /* by bit: "cpufreq-epss", ... */
extern const unsigned hakios_feature_count;

/* Says in the log which board this is and what it has; called once while the system starts. */
void hakios_board_init(void);

#endif /* _HAKIOS_BOARD_H */
