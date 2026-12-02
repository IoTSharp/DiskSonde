/*
 * Linux 存储诊断行为夹具。
 * 2026-12-02 验证故障日志、普通启动文字和显式日志文件读取。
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
        "[ 135.000] ata2: SATA link up 6.0 Gbps\n"
        "[ 135.001] EXT4-fs (sda1): Opts: errors=remount-ro\n"
        "[ 135.002] Write protecting the kernel read-only data: 1024k\n"
        "Dec  2 10:58:33 lane kernel: ata2: SError: { UnrecovData 10B8B BadCRC }\n"
        "Dec  2 10:58:33 lane kernel: ata2: hard resetting link\n"
        "[ 136.000] blk_update_request: I/O error, dev sda, sector 123\n"
        "[ 136.001] EXT4-fs error (device sda1): journal has aborted\n"
        "[ 136.002] EXT4-fs (sda1): Remounting filesystem read-only\n"
        "[ 136.003] nvme nvme0: I/O 32 QID 1 timeout, reset controller\n"
        "[ 136.004] XFS (sdb1): Metadata corruption detected";
    char log_path[] = "disksonde-os-log.XXXXXX";
    const int fd = mkstemp(log_path);
    if (fd < 0) {
        perror("mkstemp");
        return EXIT_FAILURE;
    }

    const ssize_t written = write(fd, saved_log, sizeof(saved_log) - 1);
    const int closed = close(fd);
    if (written != (ssize_t)(sizeof(saved_log) - 1) || closed != 0) {
        (void)unlink(log_path);
        perror("write fixture");
        return EXIT_FAILURE;
    }

    const ds_options options = {
        .path = "/",
        .kernel_log_path = log_path,
        .deadline_ms = 3000,
        .kernel_window_seconds = 3600
    };
    ds_report report = {0};
    ds_collect_os(&options, &report);

    int result = EXIT_SUCCESS;
    CHECK(unlink(log_path) == 0);
    CHECK(report.filesystem.state == DS_PROBE_OK);
    CHECK(report.filesystem.capacity_bytes >= report.filesystem.available_bytes);
    CHECK(report.kernel.state == DS_PROBE_OK);
    CHECK(report.kernel.truncated == 0);
    CHECK(report.kernel.records == 10);
    CHECK(report.kernel.ata_crc == 1);
    CHECK(report.kernel.ata_reset == 1);
    CHECK(report.kernel.block_io == 1);
    CHECK(report.kernel.fs_error == 2);
    CHECK(report.kernel.read_only_remount == 1);
    CHECK(report.kernel.nvme_reset == 1);

    return result;
}
