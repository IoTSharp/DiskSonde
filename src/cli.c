/* Command-line reader for the same DiskSonde v1 ABI used by applications. */
#include "disksonde.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(FILE *output)
{
    fputs("disksonde [--path PATH] [--device DEV] [--protocol auto|ata|nvme]\n"
          "          [--kernel-log FILE] [--window-seconds N] [--deadline-ms N]\n", output);
}

static int number(const char *value, uint32_t *out)
{
    char *end;
    if (value[0] < '0' || value[0] > '9')
        return 0;
    errno = 0;
    unsigned long result = strtoul(value, &end, 10);
    if (*end != '\0' || errno != 0 || result > UINT32_MAX)
        return 0;
    *out = (uint32_t)result;
    return 1;
}

static const char *probe_label(int32_t state)
{
    return state == DS_PROBE_OK ? "已读取" :
           state == DS_PROBE_ERROR ? "读取失败" : "不可用";
}

static void raw_counter(const ds_disk *disk, uint64_t bit, const char *label, uint64_t value)
{
    if (disk->available & bit)
        printf("  %s: %" PRIu64 "\n", label, value);
}

static void print_report(const ds_report *report)
{
    static const char *const levels[] = {"未能确认", "正常", "警告", "严重"};
    const ds_filesystem *fs = &report->filesystem;
    const ds_kernel *kernel = &report->kernel;
    const ds_disk *disk = &report->disk;

    printf("磁盘与文件系统诊断: %s\n", levels[report->severity]);
    printf("文件系统: %s", probe_label(fs->state));
    if (fs->state == DS_PROBE_OK)
        printf(" %s %s %s 可用/总字节=%" PRIu64 "/%" PRIu64
               " 可用/总inode=%" PRIu64 "/%" PRIu64,
               fs->device, fs->type, fs->read_only ? "只读" : "可读写",
               fs->available_bytes, fs->capacity_bytes, fs->free_inodes, fs->inodes);
    if (fs->error)
        printf(" errno=%" PRId32, fs->error);
    putchar('\n');

    printf("内核日志: %s%s 记录=%" PRIu32 " ATA CRC=%" PRIu32 " ATA 重置=%" PRIu32
           " 块 I/O=%" PRIu32 " 文件系统错误=%" PRIu32 " 只读重挂载=%" PRIu32
           " NVMe 重置=%" PRIu32, probe_label(kernel->state),
           kernel->truncated ? "（不完整）" : "", kernel->records, kernel->ata_crc,
           kernel->ata_reset, kernel->block_io, kernel->fs_error,
           kernel->read_only_remount, kernel->nvme_reset);
    if (kernel->error)
        printf(" errno=%" PRId32, kernel->error);
    putchar('\n');

    printf("SMART: %s %s %s 健康=%s", probe_label(disk->smart_state), disk->device, disk->model,
           disk->smart_health == DS_HEALTH_PASS ? "通过" :
           disk->smart_health == DS_HEALTH_FAIL ? "失败" : "未确认");
    if (disk->smart_error)
        printf(" errno=%" PRId32, disk->smart_error);
    putchar('\n');

    raw_counter(disk, DS_DISK_REALLOCATED, "ATA 重分配", disk->reallocated);
    raw_counter(disk, DS_DISK_RESERVED_USED, "ATA 已用备用块", disk->reserved_used);
    raw_counter(disk, DS_DISK_RUNTIME_BAD, "ATA 运行时坏块", disk->runtime_bad);
    raw_counter(disk, DS_DISK_UNCORRECTABLE, "ATA 报告的不可纠正错误", disk->uncorrectable);
    raw_counter(disk, DS_DISK_PENDING, "ATA 待重分配", disk->pending);
    raw_counter(disk, DS_DISK_OFFLINE_UNCORRECTABLE, "ATA 离线不可纠正", disk->offline_uncorrectable);
    raw_counter(disk, DS_DISK_CRC, "ATA UDMA CRC", disk->crc);
    raw_counter(disk, DS_DISK_ATA_PHY_ICRC, "ATA PHY ICRC", disk->ata_phy_icrc);
    raw_counter(disk, DS_DISK_LINK_SPEED, "SATA 当前链路 Mbps", disk->link_speed_mbps);
    raw_counter(disk, DS_DISK_ATA_PHY_COMRESET, "ATA PHY COMRESET", disk->ata_phy_comreset);
    raw_counter(disk, DS_DISK_ATA_ERROR_LOG, "ATA 错误日志累计", disk->ata_error_log);
    raw_counter(disk, DS_DISK_NVME_WARNING, "NVMe 关键告警位", disk->nvme_warning);
    raw_counter(disk, DS_DISK_NVME_MEDIA, "NVMe 介质错误", disk->nvme_media);
    raw_counter(disk, DS_DISK_NVME_SPARE, "NVMe 可用备用容量 %", disk->nvme_spare);
    raw_counter(disk, DS_DISK_NVME_SPARE_THRESHOLD, "NVMe 可用备用容量阈值 %", disk->nvme_spare_threshold);
    raw_counter(disk, DS_DISK_NVME_USED, "NVMe 已用寿命 %", disk->nvme_used);
    raw_counter(disk, DS_DISK_NVME_ERROR_LOG, "NVMe 错误日志累计", disk->nvme_error_log);
    raw_counter(disk, DS_DISK_POWER_HOURS, "通电小时", disk->power_hours);
    if (disk->available & DS_DISK_TEMPERATURE)
        printf("  温度 °C: %" PRId32 "\n", disk->temperature_c);

    for (unsigned i = 0; i < 32; ++i) {
        const uint32_t bit = UINT32_C(1) << i;
        if (report->findings & bit)
            printf("  %s\n", ds_finding_message_zh_v1(bit));
    }
}

int main(int argc, char *argv[])
{
    ds_options options;
    ds_options_init_v1(&options);

    for (int i = 1; i < argc; ++i) {
        const char *name = argv[i];
        if (strcmp(name, "--help") == 0) {
            usage(stdout);
            return 0;
        }
        if (i + 1 >= argc) {
            usage(stderr);
            return 64;
        }
        const char *value = argv[++i];
        if (strcmp(name, "--path") == 0)
            options.path = value;
        else if (strcmp(name, "--device") == 0)
            options.device = value;
        else if (strcmp(name, "--kernel-log") == 0)
            options.kernel_log_path = value;
        else if (strcmp(name, "--window-seconds") == 0 && number(value, &options.kernel_window_seconds))
            continue;
        else if (strcmp(name, "--deadline-ms") == 0 && number(value, &options.deadline_ms))
            continue;
        else if (strcmp(name, "--protocol") == 0) {
            if (strcmp(value, "ata") == 0)
                options.protocol = DS_PROTOCOL_ATA;
            else if (strcmp(value, "nvme") == 0)
                options.protocol = DS_PROTOCOL_NVME;
            else if (strcmp(value, "auto") != 0) {
                usage(stderr);
                return 64;
            } else {
                options.protocol = DS_PROTOCOL_AUTO;
            }
        } else {
            usage(stderr);
            return 64;
        }
    }

    ds_report report;
    if (ds_probe_v1(&options, &report) != 0) {
        usage(stderr);
        return 64;
    }
    print_report(&report);
    return report.severity == DS_OK ? 0 : report.severity == DS_WARNING ? 1 :
           report.severity == DS_CRITICAL ? 2 : 3;
}
