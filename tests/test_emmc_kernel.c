/*
 * eMMC 内核日志范围行为夹具。
 * 2026-12-02 验证同一日志中目标设备、其他设备和启动信息的归属。
 */
#define _POSIX_C_SOURCE 200809L
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define CHECK(expression) \
    do { \
        if (!(expression)) { \
            (void)fprintf(stderr, "line %d: %s\n", __LINE__, #expression); \
            result = EXIT_FAILURE; \
        } \
    } while (0)

int main(void)
{
    static const char saved_log[] =
        "[ 1.000] dwmmc_rockchip ff0f0000.rksdmmc: failed to get hpclk_mmc\n"
        "[ 1.001] dwmmc_rockchip ff0c0000.rksdmmc: failed to get hpclk_mmc\n"
        "[ 2.000] EXT4-fs (mmcblk0p7): recovery complete\n"
        "[ 2.001] EXT4-fs (mmcblk0p7): 10 orphan inodes deleted\n"
        "[ 2.002] EXT4-fs (mmcblk0p7): re-mounted. Opts: errors=remount-ro\n"
        "[ 3.000] blk_update_request: I/O error, dev mmcblk0, sector 123\n"
        "[ 3.001] Buffer I/O error on dev mmcblk0p7, logical block 0\n"
        "[ 3.002] mmcblk0: error -84 transferring data, sector 123\n"
        "[ 3.003] mmc0: data CRC error\n"
        "[ 3.004] mmc0: error -110 whilst initialising MMC card\n"
        "[ 3.005] mmc0: Timeout waiting for hardware interrupt\n"
        "[ 3.006] dwmmc_rockchip ff0f0000.rksdmmc: resetting controller\n"
        "[ 3.007] mmc0: sdhci: Reset 0x1 never completed\n"
        "[ 3.008] EXT4-fs error (device mmcblk0p7): journal has aborted\n"
        "[ 3.009] EXT4-fs (mmcblk0p7): Remounting filesystem read-only\n"
        "[ 4.000] mmc01: error -84, timeout waiting for hardware interrupt\n"
        "[ 4.001] mmc0-extra: command CRC error\n"
        "[ 4.002] blk_update_request: I/O error, dev mmcblk01, sector 123\n"
        "[ 4.003] EXT4-fs error (device mmcblk0p7x): journal has aborted\n"
        "[ 4.004] mmc0: error -1100 whilst initialising MMC card\n"
        "[ 4.005] dwmmc_rockchip ff0f0000.rksdmmc-extra: resetting controller\n"
        "[ 4.006] EXT4-fs (mmcblk1p7): recovery complete";
    FILE *const file = tmpfile();
    if (file == NULL) {
        perror("tmpfile");
        return EXIT_FAILURE;
    }

    int result = EXIT_SUCCESS;
    char log_path[64];
    (void)snprintf(log_path, sizeof(log_path), "/proc/self/fd/%d", fileno(file));
    if (fputs(saved_log, file) == EOF || fflush(file) != 0) {
        perror("write fixture");
        result = EXIT_FAILURE;
    } else {
        const ds_options options = {
            .path = "/", .kernel_log_path = log_path, .deadline_ms = 3000
        };
        ds_report report = {.disk.device = "/dev/mmcblk0"};
        ds_emmc emmc = {
            .identity_state = DS_PROBE_OK,
            .mmc_host = "mmc0", .controller = "ff0f0000.rksdmmc"
        };
        ds_collect_os_v2(&options, &report, &emmc);
        CHECK(report.kernel.state == DS_PROBE_OK);
        CHECK(report.kernel.error == 0);
        CHECK(report.kernel.truncated == 0);
        CHECK(report.kernel.records == 22);
        CHECK(report.kernel.block_io == 3);
        CHECK(report.kernel.fs_error == 2);
        CHECK(report.kernel.read_only_remount == 1);
        CHECK(emmc.log_crc == 2);
        CHECK(emmc.log_timeout == 2);
        CHECK(emmc.log_reset == 2);
        CHECK(emmc.log_block_io == 3);
        CHECK(emmc.log_fs_error == 1);
        CHECK(emmc.log_ro_remount == 1);
        CHECK(emmc.log_journal_replay == 2);
        CHECK(emmc.log_clock_warning == 1);

        report = (ds_report){.disk.device = "/dev/mmcblk0"};
        emmc = (ds_emmc){.identity_state = DS_PROBE_UNAVAILABLE, .mmc_host = "mmc0"};
        ds_collect_os_v2(&options, &report, &emmc);
        CHECK(report.kernel.records == 22);
        CHECK(emmc.log_crc == 0);
        CHECK(emmc.log_timeout == 0);
        CHECK(emmc.log_fs_error == 0);
    }
    CHECK(fclose(file) == 0);
    return result;
}
