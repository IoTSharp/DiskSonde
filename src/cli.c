/* DiskSonde CLI with human-readable diagnostics and versioned JSON evidence. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "disksonde.h"
#include "help.h"
#include "mcp.h"
#include "mcp_json.h"
#ifdef DISKSONDE_LANE_HTTP
#include "lane_http.h"
#endif

#include <errno.h>
#include <inttypes.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/wait.h>
#include <unistd.h>
#include <linux/magic.h>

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

static const char *probe_code(int32_t state)
{
    return state == DS_PROBE_OK ? "ok" :
           state == DS_PROBE_ERROR ? "error" : "unavailable";
}

static const char *protocol_code(int32_t protocol)
{
    switch (protocol) {
    case DS_PROTOCOL_ATA:  return "ata";
    case DS_PROTOCOL_NVME: return "nvme";
    case DS_PROTOCOL_EMMC: return "emmc";
    case DS_PROTOCOL_AUTO: return "auto";
    default: return "other";
    }
}

static const char *health_source(int32_t source)
{
    switch (source) {
    case DS_EMMC_SOURCE_IOCTL: return "ioctl";
    case DS_EMMC_SOURCE_SYSFS: return "sysfs";
    case DS_EMMC_SOURCE_DEBUGFS: return "debugfs";
    default: return "none";
    }
}

/* The input strings come from the kernel or probe. Keep JSON valid even if a
 * device supplies a model name containing an invalid UTF-8 byte. */
static size_t utf8_size(const unsigned char *value)
{
    const unsigned char first = value[0];
    size_t length = first >= 0xc2 && first <= 0xdf ? 2 :
                    first >= 0xe0 && first <= 0xef ? 3 :
                    first >= 0xf0 && first <= 0xf4 ? 4 : 0;
    for (size_t index = 1; index < length; ++index) {
        if (value[index] < 0x80 || value[index] > 0xbf)
            return 0;
    }
    if (length >= 3 && ((first == 0xe0 && value[1] < 0xa0) ||
        (first == 0xed && value[1] > 0x9f) || (first == 0xf0 && value[1] < 0x90) ||
        (first == 0xf4 && value[1] > 0x8f)))
        length = 0;
    return length;
}

static void json_string(FILE *out, const char *value)
{
    if (value == NULL || value[0] == '\0') {
        fputs("null", out);
        return;
    }
    fputc('"', out);
    const unsigned char *cursor = (const unsigned char *)value;
    /* All current caller strings have storage for at most 128 bytes. */
    for (size_t index = 0; index < 128 && *cursor != '\0'; ++index) {
        const unsigned char byte = *cursor;
        if (byte == '"' || byte == '\\') {
            fputc('\\', out);
            fputc(byte, out);
        } else if (byte < 0x20 || byte >= 0x7f) {
            const size_t length = utf8_size(cursor);
            if (length > 0) {
                fwrite(cursor, 1, length, out);
                cursor += length;
                continue;
            }
            fprintf(out, "\\u%04x", (unsigned)byte);
        } else {
            fputc(byte, out);
        }
        ++cursor;
    }
    fputc('"', out);
}

static void json_nullable_number(FILE *out, int present, uint64_t value)
{
    if (present)
        fprintf(out, "%" PRIu64, value);
    else
        fputs("null", out);
}

static void evidence_number(FILE *out, int json, const char *key, const char *label,
                            int present, uint64_t value)
{
    if (json) {
        fprintf(out, ",\"%s\":", key);
        json_nullable_number(out, present, value);
    } else if (present) {
        fprintf(out, "  %s: %" PRIu64 "\n", label, value);
    }
}

static void evidence_string(FILE *out, int json, const char *key, const char *label, const char *value)
{
    if (json) {
        fprintf(out, ",\"%s\":", key);
        json_string(out, value);
    } else if (value != NULL && value[0] != '\0') {
        fprintf(out, "  %s: %s\n", label, value);
    }
}

static void evidence_bool(FILE *out, int json, const char *key, const char *label,
                          int present, int value)
{
    if (json)
        fprintf(out, ",\"%s\":%s", key, present ? (value ? "true" : "false") : "null");
    else if (present)
        fprintf(out, "  %s: %s\n", label, value ? "是" : "否");
}

static void emmc_register(FILE *out, int json, const char *key, const char *label,
                          int present, uint32_t raw, int lifetime)
{
    const char *code = "unavailable";
    const char *description = "不可用";
    const int estimate = present && lifetime && raw >= 1 && raw <= 10;
    if (present) {
        code = raw == 0 ? "undefined" : "reserved";
        description = raw == 0 ? "未定义" : "保留值";
        if (estimate) {
            code = "estimated";
        } else if (lifetime && raw == 11) {
            code = "exceeded";
            description = "已超过预计寿命";
        } else if (!lifetime && raw >= 1 && raw <= 3) {
            static const char *const status[] = {"normal", "warning", "urgent"};
            static const char *const meaning[] = {
                "备用块消耗正常", "备用块消耗达到 80% 门槛", "备用块消耗达到 90% 门槛"
            };
            code = status[raw - 1];
            description = meaning[raw - 1];
        }
    }
    if (json) {
        fprintf(out, ",\"%s\":{\"raw\":", key);
        json_nullable_number(out, present, raw);
        fprintf(out, ",\"status\":\"%s\"", code);
        if (lifetime) {
            evidence_number(out, 1, "used_percent_min", NULL, estimate, estimate ? (raw - 1) * 10 : 0);
            evidence_number(out, 1, "used_percent_max", NULL, estimate, estimate ? raw * 10 : 0);
        }
        fputc('}', out);
    } else if (estimate) {
        fprintf(out, "  %s: 0x%02" PRIx32 "（已用 %" PRIu32 "%%–%" PRIu32 "%%）\n",
               label, raw, (raw - 1) * 10, raw * 10);
    } else if (present) {
        fprintf(out, "  %s: 0x%02" PRIx32 "（%s）\n", label, raw, description);
    } else {
        fprintf(out, "  %s: %s\n", label, description);
    }
}

static int emmc_attempted(const ds_report_v2 *report)
{
    return report->base.disk.protocol == DS_PROTOCOL_EMMC ||
           report->emmc.identity_state != DS_PROBE_UNAVAILABLE ||
           report->emmc.identity_error != 0 || report->emmc.card_type[0] != '\0';
}

static void print_emmc(FILE *out, const ds_report_v2 *report, int json)
{
    const ds_emmc *emmc = &report->emmc;
    const ds_kernel *kernel = &report->base.kernel;
    const int log_available = emmc->identity_state == DS_PROBE_OK &&
                              (kernel->state == DS_PROBE_OK || kernel->records != 0);
    if (!emmc_attempted(report)) {
        if (json)
            fputs("null", out);
        return;
    }

    if (json) {
        fprintf(out, "{\"identity_state\":\"%s\"", probe_code(emmc->identity_state));
        evidence_number(out, 1, "identity_errno", NULL, emmc->identity_error != 0, emmc->identity_error);
        evidence_string(out, 1, "health_state", NULL, probe_code(emmc->health_state));
    } else {
        fprintf(out, "eMMC: %s", probe_label(emmc->identity_state));
        if (emmc->identity_error)
            fprintf(out, " errno=%" PRId32, emmc->identity_error);
        fprintf(out, " 健康证据=%s\n", probe_label(emmc->health_state));
    }
    evidence_string(out, json, "health_source", "健康数据来源", health_source(emmc->health_source));
    evidence_number(out, json, "health_errno", "健康读取 errno", emmc->health_error != 0, emmc->health_error);
    evidence_number(out, json, "ioctl_errno", "MMC ioctl errno", emmc->ioctl_error != 0, emmc->ioctl_error);

#define STRING(field, label) evidence_string(out, json, #field, label, emmc->field)
#define NUMBER(field, bit, label) evidence_number(out, json, #field, label, emmc->available & (bit), emmc->field)
#define BOOLEAN(field, bit, label) evidence_bool(out, json, #field, label, emmc->available & (bit), emmc->field != 0)
#define LOG(field, key, label) evidence_number(out, json, key, label, log_available, emmc->field)
    STRING(card_type, "介质类型");
    STRING(product, "CID 产品名");
    STRING(manufacturer, "厂商");
    NUMBER(manfid, DS_EMMC_MANFID, "CID 厂商 ID");
    NUMBER(oemid, DS_EMMC_OEMID, "CID OEM ID");
    STRING(date, "CID 制造年月");
    STRING(cid_hwrev, "CID 硬件修订");
    STRING(sysfs_fwrev, "内核报告的固件修订");
    STRING(cid_prv, "CID 产品修订");
    STRING(mmc_host, "MMC 主机");
    STRING(controller, "控制器");
    STRING(controller_driver, "控制器驱动");
    STRING(block_driver, "块设备驱动");
    STRING(partition, "业务目录分区");
    STRING(mount_point, "业务目录挂载点");
    STRING(timing, "总线时序");
    NUMBER(bus_width, DS_EMMC_BUS_WIDTH, "总线宽度 bit");
    NUMBER(bus_clock_hz, DS_EMMC_BUS_CLOCK, "总线时钟 Hz");
    NUMBER(capacity_bytes, DS_EMMC_CAPACITY, "盘体用户区字节");
    BOOLEAN(read_only, DS_EMMC_READ_ONLY, "块设备只读");
    BOOLEAN(removable, DS_EMMC_REMOVABLE, "可移除");
    NUMBER(logical_block_bytes, DS_EMMC_LOGICAL_BLOCK, "逻辑块字节");
    NUMBER(physical_block_bytes, DS_EMMC_PHYSICAL_BLOCK, "物理块字节");
    NUMBER(erase_bytes, DS_EMMC_ERASE_SIZE, "擦除粒度字节");
    NUMBER(ext_csd_rev, DS_EMMC_EXT_CSD_REV, "EXT_CSD_REV");
    NUMBER(ext_csd_device_type, DS_EMMC_DEVICE_TYPE, "EXT_CSD DEVICE_TYPE 能力位");
    NUMBER(ext_csd_hs_timing, DS_EMMC_HS_TIMING, "EXT_CSD HS_TIMING 原值");
    NUMBER(ext_csd_sectors, DS_EMMC_SEC_COUNT, "EXT_CSD SEC_COUNT 扇区");
    evidence_string(out, json, "firmware_hex", "EXT_CSD 固件字节",
                    emmc->available & DS_EMMC_EXT_CSD_FIRMWARE ? emmc->firmware_hex : NULL);
    evidence_string(out, json, "vendor_health_hex", "厂商健康区原始字节",
                    emmc->available & DS_EMMC_VENDOR_HEALTH ? emmc->vendor_health_hex : NULL);
    emmc_register(out, json, "pre_eol", "PRE_EOL_INFO", emmc->available & DS_EMMC_PRE_EOL, emmc->pre_eol, 0);
    emmc_register(out, json, "life_a", "寿命 A", emmc->available & DS_EMMC_LIFE_A, emmc->life_a, 1);
    emmc_register(out, json, "life_b", "寿命 B", emmc->available & DS_EMMC_LIFE_B, emmc->life_b, 1);

    if (json)
        fputs(",\"block_stats\":{\"scope\":\"device_since_registration\",\"sector_bytes\":512", out);
    NUMBER(read_ios, DS_EMMC_BLOCK_STATS, "块层累计读操作");
    NUMBER(write_ios, DS_EMMC_BLOCK_STATS, "块层累计写操作");
    NUMBER(read_sectors, DS_EMMC_BLOCK_STATS, "块层累计读扇区（512 字节）");
    NUMBER(write_sectors, DS_EMMC_BLOCK_STATS, "块层累计写扇区（512 字节）");
    if (json)
        fputs("},\"ext4\":{\"source\":\"sysfs\"", out);
    NUMBER(ext4_errors, DS_EMMC_EXT4_ERRORS, "ext4 错误计数");
    NUMBER(ext4_first_error_epoch, DS_EMMC_EXT4_FIRST_ERROR, "ext4 首次错误 Unix 秒");
    NUMBER(ext4_last_error_epoch, DS_EMMC_EXT4_LAST_ERROR, "ext4 末次错误 Unix 秒");
    NUMBER(ext4_lifetime_write_kib, DS_EMMC_EXT4_LIFETIME_WRITE, "ext4 生命周期写入 KiB");
    NUMBER(ext4_session_write_kib, DS_EMMC_EXT4_SESSION_WRITE, "ext4 挂载会话写入 KiB");
    if (json)
        fputs("},\"host_errors\":{\"source\":\"debugfs\"", out);
    NUMBER(host_cmd_crc, DS_EMMC_HOST_CMD_CRC, "主控命令 CRC 累计");
    NUMBER(host_data_crc, DS_EMMC_HOST_DATA_CRC, "主控数据 CRC 累计");
    NUMBER(host_cmd_timeout, DS_EMMC_HOST_CMD_TIMEOUT, "主控命令超时累计");
    NUMBER(host_data_timeout, DS_EMMC_HOST_DATA_TIMEOUT, "主控数据超时累计");
    NUMBER(host_adma, DS_EMMC_HOST_ADMA, "主控 ADMA 错误累计");
    if (json) {
        fprintf(out, "},\"log\":{\"scope\":\"device\",\"state\":\"%s\"",
               probe_code(emmc->identity_state == DS_PROBE_OK ? kernel->state : DS_PROBE_UNAVAILABLE));
        evidence_bool(out, 1, "truncated", NULL, emmc->identity_state == DS_PROBE_OK, kernel->truncated != 0);
    } else {
        fprintf(out, "  eMMC 目标内核日志: %s%s\n",
               probe_label(emmc->identity_state == DS_PROBE_OK ? kernel->state : DS_PROBE_UNAVAILABLE),
               log_available && kernel->truncated ? "（不完整）" : "");
    }
    LOG(log_crc, "crc", "目标 CRC 日志");
    LOG(log_timeout, "timeout", "目标超时日志");
    LOG(log_reset, "reset", "目标复位日志");
    LOG(log_block_io, "block_io", "目标块 I/O 错误日志");
    LOG(log_fs_error, "fs_error", "目标文件系统错误日志");
    LOG(log_ro_remount, "read_only_remount", "目标只读重挂载日志");
    LOG(log_journal_replay, "journal_replay", "目标文件系统日志恢复");
    LOG(log_clock_warning, "clock_warning", "目标时钟警告记录");
    if (json)
        fputs("}}", out);
#undef LOG
#undef BOOLEAN
#undef NUMBER
#undef STRING
}

static void raw_counter(const ds_disk *disk, uint64_t bit, const char *label, uint64_t value)
{
    if (disk->available & bit)
        printf("  %s: %" PRIu64 "\n", label, value);
}

static void print_report(const ds_report_v2 *snapshot)
{
    static const char *const levels[] = {"未能确认", "正常", "警告", "严重"};
    const ds_report *report = &snapshot->base;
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

    print_emmc(stdout, snapshot, 0);

    for (unsigned i = 0; i < 32; ++i) {
        const uint32_t bit = UINT32_C(1) << i;
        const char *message = NULL;
        if (report->findings & bit)
            message = ds_finding_message_zh_v2(bit);
        if (message != NULL)
            printf("  %s\n", message);
    }
}

static void print_json(FILE *out, const ds_report_v2 *snapshot, const ds_options *options, time_t sampled_at)
{
    static const char *const levels[] = {"unknown", "ok", "warning", "critical"};
    const ds_report *report = &snapshot->base;
    const ds_filesystem *fs = &report->filesystem;
    const ds_kernel *kernel = &report->kernel;
    const ds_disk *disk = &report->disk;
    const int fs_available = fs->state == DS_PROBE_OK;
    const int kernel_available = kernel->state == DS_PROBE_OK || kernel->records != 0;
    const int live = options->kernel_log_path == NULL;
    fprintf(out, "{\"schema_version\":2,\"severity\":\"%s\",\"findings\":%" PRIu32,
           levels[report->severity], report->findings);
    char utc[32] = {0};
    const struct tm *const tm = gmtime(&sampled_at);
    if (sampled_at != (time_t)-1 && tm != NULL)
        (void)strftime(utc, sizeof utc, "%Y-%m-%dT%H:%M:%SZ", tm);
    evidence_string(out, 1, "sampled_at_utc", NULL, utc);
    fprintf(out, ",\"filesystem\":{\"state\":\"%s\"", probe_code(fs->state));
    evidence_number(out, 1, "errno", NULL, fs->error != 0, fs->error);
    evidence_string(out, 1, "device", NULL, fs->device);
    evidence_string(out, 1, "type", NULL, fs->type);
    evidence_bool(out, 1, "read_only", NULL, fs_available, fs->read_only != 0);
    evidence_number(out, 1, "capacity_bytes", NULL, fs_available, fs->capacity_bytes);
    evidence_number(out, 1, "available_bytes", NULL, fs_available, fs->available_bytes);
    evidence_number(out, 1, "inodes", NULL, fs_available, fs->inodes);
    evidence_number(out, 1, "free_inodes", NULL, fs_available, fs->free_inodes);
    fprintf(out, "},\"kernel\":{\"scope\":\"host\",\"source\":\"%s\",\"state\":\"%s\"",
           live ? "live" : "saved", probe_code(kernel->state));
    evidence_number(out, 1, "window_seconds", NULL, live, options->kernel_window_seconds);
    evidence_number(out, 1, "errno", NULL, kernel->error != 0, kernel->error);
    evidence_bool(out, 1, "truncated", NULL, 1, kernel->truncated != 0);
    evidence_number(out, 1, "records", NULL, kernel_available, kernel->records);
    evidence_number(out, 1, "ata_crc", NULL, kernel_available, kernel->ata_crc);
    evidence_number(out, 1, "ata_reset", NULL, kernel_available, kernel->ata_reset);
    evidence_number(out, 1, "block_io", NULL, kernel_available, kernel->block_io);
    evidence_number(out, 1, "fs_error", NULL, kernel_available, kernel->fs_error);
    evidence_number(out, 1, "read_only_remount", NULL, kernel_available, kernel->read_only_remount);
    evidence_number(out, 1, "nvme_reset", NULL, kernel_available, kernel->nvme_reset);
    fprintf(out, "},\"disk\":{\"protocol\":\"%s\"", protocol_code(disk->protocol));
    evidence_string(out, 1, "device", NULL, disk->device);
    evidence_string(out, 1, "model", NULL, disk->model);
    evidence_string(out, 1, "smart_state", NULL, probe_code(disk->smart_state));
    evidence_number(out, 1, "smart_errno", NULL, disk->smart_error != 0, disk->smart_error);
    evidence_string(out, 1, "smart_health", NULL, disk->smart_health == DS_HEALTH_PASS ? "pass" :
                                             disk->smart_health == DS_HEALTH_FAIL ? "fail" : "unknown");
#define DISK(field, bit) evidence_number(out, 1, #field, NULL, (disk->available & (bit)) != 0, disk->field)
    DISK(reallocated, DS_DISK_REALLOCATED);
    DISK(reserved_used, DS_DISK_RESERVED_USED);
    DISK(runtime_bad, DS_DISK_RUNTIME_BAD);
    DISK(uncorrectable, DS_DISK_UNCORRECTABLE);
    DISK(crc, DS_DISK_CRC);
    DISK(power_hours, DS_DISK_POWER_HOURS);
    DISK(pending, DS_DISK_PENDING);
    DISK(offline_uncorrectable, DS_DISK_OFFLINE_UNCORRECTABLE);
    DISK(ata_phy_icrc, DS_DISK_ATA_PHY_ICRC);
    DISK(ata_phy_comreset, DS_DISK_ATA_PHY_COMRESET);
    DISK(ata_error_log, DS_DISK_ATA_ERROR_LOG);
    DISK(nvme_warning, DS_DISK_NVME_WARNING);
    DISK(nvme_media, DS_DISK_NVME_MEDIA);
    DISK(nvme_spare, DS_DISK_NVME_SPARE);
    DISK(nvme_spare_threshold, DS_DISK_NVME_SPARE_THRESHOLD);
    DISK(nvme_used, DS_DISK_NVME_USED);
    DISK(nvme_error_log, DS_DISK_NVME_ERROR_LOG);
    DISK(link_speed_mbps, DS_DISK_LINK_SPEED);
#undef DISK
    fputs(",\"temperature_c\":", out);
    if (disk->available & DS_DISK_TEMPERATURE)
        fprintf(out, "%" PRId32, disk->temperature_c);
    else
        fputs("null", out);
    fputs("},\"emmc\":", out);
    print_emmc(out, snapshot, 1);
    fputc('}', out);
}

char *ds_cli_report_json(const ds_report_v2 *report, const ds_options *options, time_t sampled_at)
{
    char *json = NULL;
    size_t length = 0;
    FILE *const out = open_memstream(&json, &length);
    if (out == NULL)
        return NULL;
    print_json(out, report, options, sampled_at);
    const int write_error = ferror(out);
    if (fclose(out) != 0 || write_error) {
        free(json);
        return NULL;
    }
    return json;
}

static int help_language(const char *value)
{
    if (strcmp(value, "auto") == 0)
        return ds_help_locale_is_zh();
    if (strcmp(value, "zh") == 0)
        return 1;
    if (strcmp(value, "en") == 0)
        return 0;
    return -1;
}

/* Keep the group leader unreaped until signals have been sent to its group. */
static int wait_bounded(pid_t child, const sigset_t *signals, struct timespec deadline)
{
    for (unsigned attempt = 0; attempt < 64; ++attempt) {
        siginfo_t info;
        memset(&info, 0, sizeof info);
        if (waitid(P_PID, (id_t)child, &info, WEXITED | WNOHANG | WNOWAIT) != 0)
            return -1;
        if (info.si_pid == child)
            return SIGCHLD;

        struct timespec now;
        if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
            return -1;
        struct timespec remaining = {deadline.tv_sec - now.tv_sec, deadline.tv_nsec - now.tv_nsec};
        if (remaining.tv_nsec < 0) {
            --remaining.tv_sec;
            remaining.tv_nsec += 1000000000L;
        }
        if (remaining.tv_sec < 0)
            return 0;

        const int received = sigtimedwait(signals, NULL, &remaining);
        if (received < 0 && errno == EAGAIN)
            return 0;
        if (received != SIGCHLD && !(received < 0 && errno == EINTR))
            return received;
    }
    return -1;
}

static int run_bounded(int argc, char *argv[])
{
    uint32_t seconds, grace;
    if (argc < 4 || !number(argv[0], &seconds) || !number(argv[1], &grace) ||
        seconds == 0 || seconds > 300 || grace == 0 || grace > 10 ||
        strcmp(argv[2], "--") != 0)
        return 125;

    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) != 0)
        return 125;
    deadline.tv_sec += seconds;

    sigset_t signals, inherited;
    sigemptyset(&signals);
    sigaddset(&signals, SIGCHLD);
    sigaddset(&signals, SIGTERM);
    sigaddset(&signals, SIGHUP);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGQUIT);
    if (sigprocmask(SIG_BLOCK, &signals, &inherited) != 0 ||
        signal(SIGCHLD, SIG_DFL) == SIG_ERR)
        return 125;

    const pid_t child = fork();
    if (child < 0)
        return 125;
    if (child == 0) {
        if (setpgid(0, 0) != 0 || sigprocmask(SIG_SETMASK, &inherited, NULL) != 0)
            _exit(125);
        execvp(argv[3], &argv[3]);
        _exit(127);
    }
    (void)setpgid(child, child);
    const int result = wait_bounded(child, &signals, deadline);
    int status;
    if (result == SIGCHLD) {
        (void)kill(-child, SIGKILL);
        if (waitpid(child, &status, 0) != child)
            return 125;
        if (WIFEXITED(status))
            return WEXITSTATUS(status);
        return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 125;
    }

    (void)kill(-child, SIGTERM);
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) == 0) {
        deadline.tv_sec += grace;
        (void)wait_bounded(child, &signals, deadline);
    }
    (void)kill(-child, SIGKILL);
    /* An uninterruptible ioctl can keep the child alive and holding its lock. */
    (void)waitpid(child, &status, WNOHANG);
    if (result == 0)
        return 124;
    return result > 0 ? 128 + result : 125;
}

static int parse_probe_option(const char *name, const char *value, ds_options *options, int *json)
{
    if (strcmp(name, "--path") == 0)
        options->path = value;
    else if (strcmp(name, "--device") == 0)
        options->device = value;
    else if (strcmp(name, "--kernel-log") == 0)
        options->kernel_log_path = value;
    else if (strcmp(name, "--window-seconds") == 0)
        return number(value, &options->kernel_window_seconds);
    else if (strcmp(name, "--deadline-ms") == 0)
        return number(value, &options->deadline_ms);
    else if (strcmp(name, "--protocol") == 0) {
        if (strcmp(value, "ata") == 0)
            options->protocol = DS_PROTOCOL_ATA;
        else if (strcmp(value, "nvme") == 0)
            options->protocol = DS_PROTOCOL_NVME;
        else if (strcmp(value, "emmc") == 0)
            options->protocol = DS_PROTOCOL_EMMC;
        else if (strcmp(value, "auto") == 0)
            options->protocol = DS_PROTOCOL_AUTO;
        else
            return 0;
    } else if (strcmp(name, "--format") == 0 && strcmp(value, "json") == 0)
        *json = 1;
    else if (strcmp(name, "--format") == 0 && strcmp(value, "text") == 0)
        *json = 0;
    else
        return 0;
    return 1;
}

/* Only an explicit LaneApp off-duty response permits a scheduled probe. */
int ds_lane_duty_status(const char *input, size_t length)
{
    mcp_json_doc doc;
    uint32_t code;
    if (length > MCP_JSON_MAX_BYTES || !mcp_json_parse(&doc, input, length) ||
        !mcp_json_u32(&doc, mcp_json_get(&doc, 0, "code"), &code) || code != 0)
        return 2;

    const int data = mcp_json_get(&doc, 0, "data");
    const int login = mcp_json_get(&doc, data, "loginStatus");
    if (mcp_json_is_string(&doc, login, "0"))
        return 0;
    return mcp_json_is_string(&doc, login, "1") ? 1 : 2;
}

int main(int argc, char *argv[])
{
    if (argc == 4 && strcmp(argv[1], "--lane-rename") == 0)
        return rename(argv[2], argv[3]) != 0;
    if (argc == 3 && strcmp(argv[1], "--lane-private-dir") == 0) {
        struct stat info;
        return lstat(argv[2], &info) != 0 || !S_ISDIR(info.st_mode) ||
               info.st_uid != 0 || (info.st_mode & 07777) != 0700;
    }
    if (argc == 3 && strcmp(argv[1], "--lane-tmpfs") == 0) {
        struct statfs info;
        return statfs(argv[2], &info) != 0 || info.f_type != TMPFS_MAGIC;
    }
    if (argc >= 2 && strcmp(argv[1], "--run-bounded") == 0)
        return run_bounded(argc - 2, argv + 2);
    if (argc == 2 && strcmp(argv[1], "--lane-off-duty") == 0) {
        char input[MCP_JSON_MAX_BYTES + 1];
        const size_t length = fread(input, 1, sizeof input, stdin);
        return ferror(stdin) || ds_lane_duty_status(input, length) != 0;
    }
#ifdef DISKSONDE_LANE_HTTP
    if (argc >= 2 && strcmp(argv[1], "--lane-http") == 0)
        return ds_lane_http(argc - 2, argv + 2);
#endif

    ds_options options;
    int json = 0, mcp = 0, help = 0, have_probe_option = 0;
    int zh = ds_help_locale_is_zh();
    ds_options_init_v1(&options);

    for (int i = 1; i < argc; ++i) {
        const char *const name = argv[i];
        if (strcmp(name, "--help") == 0 || strcmp(name, "-h") == 0) {
            help = 1;
        } else if (strcmp(name, "--help-ai") == 0) {
            help = 2;
        } else if (strcmp(name, "--mcp") == 0) {
            mcp = 1;
        } else if (strcmp(name, "--lang") == 0 && i + 1 < argc) {
            zh = help_language(argv[++i]);
            if (zh < 0)
                goto invalid;
        } else if (strncmp(name, "--lang=", 7) == 0) {
            zh = help_language(name + 7);
            if (zh < 0)
                goto invalid;
        } else if (i + 1 < argc) {
            if (!parse_probe_option(name, argv[++i], &options, &json))
                goto invalid;
            have_probe_option = 1;
        } else {
            goto invalid;
        }
    }

    if (help) {
        ds_help_print(stdout, zh, help == 2);
        return 0;
    }
    if (mcp) {
        if (have_probe_option)
            goto invalid;
        return ds_mcp_serve();
    }

    ds_report_v2 report;
    const time_t sampled_at = time(NULL);
    if (ds_probe_v2(&options, &report) != 0)
        goto invalid;
    if (json) {
        print_json(stdout, &report, &options, sampled_at);
        putchar('\n');
    } else {
        print_report(&report);
    }
    return report.base.severity == DS_OK ? 0 : report.base.severity == DS_WARNING ? 1 :
           report.base.severity == DS_CRITICAL ? 2 : 3;

invalid:
    ds_help_usage(stderr);
    return 64;
}
