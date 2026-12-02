/* Linux storage report composition and the public DiskSonde v1 ABI. */
#include "internal.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

#define DS_MIB (UINT64_C(1024) * 1024)

static const char *const messages[] = {
    "业务目录所在文件系统已只读",
    "业务目录所在文件系统剩余空间不足",
    "业务目录所在文件系统可用 inode 不足",
    "内核记录到磁盘传输错误或链路重置",
    "内核记录到块设备 I/O 错误",
    "内核记录到文件系统错误或只读重挂载",
    "磁盘 SMART 健康检查告警",
    "磁盘记录到坏块、重映射、不可纠正错误或介质磨损告警",
    "磁盘保留有 SATA CRC 或链路重置记录",
    "业务目录或文件系统状态无法读取",
    "内核存储日志不可用或读取不完整",
    "目标磁盘 SMART 状态未能确认",
    "业务目录所在文件系统可用空间已耗尽",
    "业务目录所在文件系统可用 inode 已耗尽"
};

static const char *const emmc_messages[] = {
    "目标 eMMC 寿命或备用块状态未能确认",
    "eMMC 至少一类闪存的估计寿命已消耗 80% 或以上",
    "eMMC 至少一类闪存已超过设备估计寿命",
    "eMMC 备用块消耗达到预警门槛",
    "eMMC 备用块消耗达到紧急门槛",
    "eMMC 整盘已只读",
    "eMMC 上的 ext4 超级块保留有历史错误",
    "eMMC 主控保留有 CRC、超时或 DMA 错误计数"
};

void ds_options_init_v1(ds_options *options)
{
    if (options != NULL) {
        *options = (ds_options){
            .path = "/", .deadline_ms = 3000, .kernel_window_seconds = 900
        };
    }
}

const char *ds_finding_message_zh_v1(uint32_t finding)
{
    for (size_t i = 0; i < sizeof messages / sizeof messages[0]; ++i) {
        if (finding == (UINT32_C(1) << i))
            return messages[i];
    }
    return NULL;
}

const char *ds_finding_message_zh_v2(uint32_t finding)
{
    for (size_t i = 0; i < sizeof emmc_messages / sizeof emmc_messages[0]; ++i) {
        if (finding == ((uint32_t)DS_FINDING_EMMC_HEALTH_UNAVAILABLE << i))
            return emmc_messages[i];
    }
    return ds_finding_message_zh_v1(finding);
}

int64_t ds_monotonic_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        return -1;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int target_device(const ds_options *options, char device[128])
{
    struct stat info;
    char path[PATH_MAX], resolved[PATH_MAX], partition[PATH_MAX];
    const int explicit_device = options->device != NULL;
    const char *node = options->device;

    if (stat(explicit_device ? node : options->path, &info) != 0)
        return errno;
    if (explicit_device && !S_ISBLK(info.st_mode) && !S_ISCHR(info.st_mode))
        return ENOTBLK;

    if (!explicit_device || S_ISBLK(info.st_mode)) {
        dev_t number = explicit_device ? info.st_rdev : info.st_dev;
        snprintf(path, sizeof path, "/sys/dev/block/%u:%u", major(number), minor(number));
        if (realpath(path, resolved) == NULL)
            return errno == ENOENT ? ENODEV : errno;

        int written = snprintf(partition, sizeof partition, "%s/partition", resolved);
        if (written < 0 || (size_t)written >= sizeof partition)
            return ENAMETOOLONG;
        if (access(partition, F_OK) == 0) {
            char *separator = strrchr(resolved, '/');
            *separator = '\0';
        }
        const char *name = strrchr(resolved, '/') + 1;
        written = snprintf(device, 128, "/dev/%s", name);
        if (written < 0 || written >= 128)
            return ENAMETOOLONG;
        if (stat(device, &info) != 0) {
            const int error = errno;
            if (explicit_device && access(partition, F_OK) != 0 &&
                realpath(node, resolved) != NULL && strlen(resolved) < 128) {
                strcpy(device, resolved);
                return 0;
            }
            return error;
        }
        return S_ISBLK(info.st_mode) ? 0 : ENOTBLK;
    }

    if (realpath(node, resolved) == NULL)
        return errno;
    if (strlen(resolved) >= 128)
        return ENAMETOOLONG;
    strcpy(device, resolved);
    return 0;
}

static int32_t guess_protocol(const char *device)
{
    const char *name = strrchr(device, '/') + 1;
    if (strncmp(name, "nvme", 4) == 0 && name[4] >= '0' && name[4] <= '9')
        return DS_PROTOCOL_NVME;
    if (strncmp(name, "sd", 2) == 0 || strncmp(name, "hd", 2) == 0)
        return DS_PROTOCOL_ATA;
    return DS_PROTOCOL_OTHER;
}

static int is_mmc_disk(const char *device)
{
    const char *name = strrchr(device, '/') + 1;
    return strncmp(name, "mmcblk", 6) == 0 && name[6] != '\0' &&
        name[6 + strspn(name + 6, "0123456789")] == '\0';
}

static int prepare_disk(const ds_options *options, ds_disk *disk, ds_emmc *emmc)
{
    const int result = target_device(options, disk->device);
    if (result != 0) {
        disk->device[0] = '\0';
        disk->smart_error = result;
        disk->smart_state = options->device == NULL ? DS_PROBE_UNAVAILABLE : DS_PROBE_ERROR;
        if (emmc != NULL && options->protocol == DS_PROTOCOL_EMMC) {
            disk->protocol = DS_PROTOCOL_EMMC;
            emmc->identity_state = disk->smart_state;
            emmc->identity_error = result;
        }
        return result;
    }

    disk->protocol = options->protocol == DS_PROTOCOL_AUTO ?
        guess_protocol(disk->device) : options->protocol;
    if (emmc != NULL && (disk->protocol == DS_PROTOCOL_EMMC ||
        (options->protocol == DS_PROTOCOL_AUTO && is_mmc_disk(disk->device)))) {
        disk->protocol = DS_PROTOCOL_EMMC;
        disk->smart_error = ENOTSUP;
    }
    return 0;
}

static void collect_smart(ds_disk *disk, int64_t deadline)
{
    const int64_t now = ds_monotonic_ms();
    if (now < 0 || now >= deadline) {
        disk->smart_state = DS_PROBE_ERROR;
        disk->smart_error = ETIMEDOUT;
    } else if (disk->protocol == DS_PROTOCOL_ATA) {
        ds_collect_ata(disk->device, disk, (uint32_t)(deadline - now));
    } else if (disk->protocol == DS_PROTOCOL_NVME) {
        ds_collect_nvme(disk->device, disk, (uint32_t)(deadline - now));
    } else {
        disk->smart_error = ENOTSUP;
    }
}

static uint32_t assess_emmc(const ds_emmc *emmc)
{
    uint32_t findings = 0;
    const uint32_t a = emmc->available & DS_EMMC_LIFE_A ? emmc->life_a : 0;
    const uint32_t b = emmc->available & DS_EMMC_LIFE_B ? emmc->life_b : 0;
    const uint32_t pre = emmc->available & DS_EMMC_PRE_EOL ? emmc->pre_eol : 0;

    if (emmc->health_state != DS_PROBE_OK || pre < 1 || pre > 3 ||
        ((a < 1 || a > 11) && (b < 1 || b > 11)))
        findings |= DS_FINDING_EMMC_HEALTH_UNAVAILABLE;
    if (a == 11 || b == 11)
        findings |= DS_FINDING_EMMC_WEAR_EXCEEDED;
    else if (a == 9 || a == 10 || b == 9 || b == 10)
        findings |= DS_FINDING_EMMC_WEAR;
    if (pre == 2)
        findings |= DS_FINDING_EMMC_SPARE_WARNING;
    else if (pre == 3)
        findings |= DS_FINDING_EMMC_SPARE_URGENT;
    if ((emmc->available & DS_EMMC_READ_ONLY) && emmc->read_only)
        findings |= DS_FINDING_EMMC_READ_ONLY;
    if ((emmc->available & DS_EMMC_EXT4_ERRORS) && emmc->ext4_errors)
        findings |= DS_FINDING_EMMC_FILESYSTEM_HISTORY;
    if (emmc->host_cmd_crc || emmc->host_data_crc || emmc->host_cmd_timeout ||
        emmc->host_data_timeout || emmc->host_adma)
        findings |= DS_FINDING_EMMC_HOST_HISTORY;
    return findings;
}

static void assess(ds_report *report, const ds_emmc *emmc)
{
    const ds_filesystem *fs = &report->filesystem;
    const ds_kernel *kernel = &report->kernel;
    const ds_disk *disk = &report->disk;
    uint32_t findings = 0;

    if (fs->state == DS_PROBE_OK) {
        if (fs->read_only)
            findings |= DS_FINDING_READ_ONLY;
        if (fs->capacity_bytes != 0 && fs->available_bytes == 0)
            findings |= DS_FINDING_NO_SPACE;
        else if (fs->capacity_bytes >= DS_MIB && (fs->available_bytes <= fs->capacity_bytes / 20 ||
            (fs->capacity_bytes >= 512 * DS_MIB && fs->available_bytes < 128 * DS_MIB)))
            findings |= DS_FINDING_LOW_SPACE;
        if (fs->inodes != 0 && fs->free_inodes == 0)
            findings |= DS_FINDING_NO_INODES;
        else if (fs->inodes != 0 && fs->free_inodes <= fs->inodes / 20)
            findings |= DS_FINDING_LOW_INODES;
    } else {
        findings |= DS_FINDING_FILESYSTEM_UNAVAILABLE;
    }

    const int is_emmc = emmc != NULL && disk->protocol == DS_PROTOCOL_EMMC;
    if (is_emmc ? emmc->log_crc || emmc->log_timeout || emmc->log_reset :
        kernel->ata_crc || kernel->ata_reset || kernel->nvme_reset)
        findings |= DS_FINDING_KERNEL_LINK;
    if (is_emmc ? emmc->log_block_io : kernel->block_io)
        findings |= DS_FINDING_KERNEL_IO;
    if (is_emmc ? emmc->log_fs_error || emmc->log_ro_remount :
        kernel->fs_error || kernel->read_only_remount)
        findings |= DS_FINDING_KERNEL_FILESYSTEM;
    if (kernel->state != DS_PROBE_OK || kernel->truncated)
        findings |= DS_FINDING_KERNEL_UNAVAILABLE;

    if (is_emmc)
        findings |= assess_emmc(emmc);
    else if (disk->smart_state != DS_PROBE_OK || disk->smart_health == DS_HEALTH_UNKNOWN)
        findings |= DS_FINDING_SMART_UNAVAILABLE;
    if (disk->smart_health == DS_HEALTH_FAIL || disk->nvme_warning)
        findings |= DS_FINDING_SMART_HEALTH;
    if (disk->reallocated || disk->reserved_used || disk->runtime_bad || disk->uncorrectable ||
        disk->pending || disk->offline_uncorrectable || disk->nvme_media ||
        disk->nvme_used >= 100 || ((disk->available & DS_DISK_NVME_SPARE_THRESHOLD) &&
        (disk->available & DS_DISK_NVME_SPARE) && disk->nvme_spare < disk->nvme_spare_threshold))
        findings |= DS_FINDING_MEDIA;
    if (disk->crc || disk->ata_phy_icrc)
        findings |= DS_FINDING_LINK_HISTORY;

    const uint32_t critical = DS_FINDING_READ_ONLY | DS_FINDING_NO_SPACE | DS_FINDING_NO_INODES |
        DS_FINDING_KERNEL_IO | DS_FINDING_KERNEL_FILESYSTEM | DS_FINDING_SMART_HEALTH |
        DS_FINDING_EMMC_WEAR_EXCEEDED | DS_FINDING_EMMC_SPARE_URGENT | DS_FINDING_EMMC_READ_ONLY;
    const uint32_t unavailable = DS_FINDING_FILESYSTEM_UNAVAILABLE |
        DS_FINDING_KERNEL_UNAVAILABLE | DS_FINDING_SMART_UNAVAILABLE |
        DS_FINDING_EMMC_HEALTH_UNAVAILABLE;
    report->findings = findings;
    if (findings & critical)
        report->severity = DS_CRITICAL;
    else if (findings & ~unavailable)
        report->severity = DS_WARNING;
    else
        report->severity = findings != 0 ? DS_UNKNOWN : DS_OK;
}

static int probe(const ds_options *options, ds_report *report, ds_emmc *emmc)
{
    if (options == NULL || report == NULL || options->path == NULL || options->path[0] == '\0' ||
        (options->device != NULL && options->device[0] == '\0') ||
        (options->kernel_log_path != NULL && options->kernel_log_path[0] == '\0') ||
        options->deadline_ms < 100 || options->deadline_ms > 30000 ||
        options->kernel_window_seconds < 1 || options->kernel_window_seconds > 86400 ||
        options->protocol < DS_PROTOCOL_AUTO ||
        options->protocol > (emmc != NULL ? DS_PROTOCOL_EMMC : DS_PROTOCOL_OTHER))
        return EINVAL;

    memset(report, 0, sizeof *report);
    if (emmc != NULL)
        memset(emmc, 0, sizeof *emmc);
    const int64_t start = ds_monotonic_ms();
    if (start < 0) {
        const int error = errno;
        report->filesystem.error = error;
        report->kernel.error = error;
        report->disk.smart_error = error;
    } else {
        int device_error = 0;
        const int64_t deadline = start + options->deadline_ms;
        ds_options os_options = *options;
        os_options.deadline_ms /= 3;
        if (emmc != NULL) {
            device_error = prepare_disk(options, &report->disk, emmc);
            if (device_error == 0 && report->disk.protocol == DS_PROTOCOL_EMMC) {
                const int error = ds_collect_emmc(report->disk.device, options->path, deadline, emmc);
                if (error != 0)
                    emmc->identity_error = error;
                if (error == ENOTSUP)
                    report->disk.protocol = DS_PROTOCOL_OTHER;
                if (emmc->product[0] != '\0')
                    snprintf(report->disk.model, sizeof report->disk.model, "%s", emmc->product);
            }
            const int64_t now = ds_monotonic_ms();
            const int64_t remaining = now >= 0 ? deadline - now : 0;
            if (remaining <= 0)
                os_options.deadline_ms = 0;
            else if (remaining < os_options.deadline_ms)
                os_options.deadline_ms = (uint32_t)remaining;
        }
        ds_collect_os_v2(&os_options, report, emmc);
        if (emmc == NULL)
            device_error = prepare_disk(options, &report->disk, NULL);
        if (device_error == 0 && report->disk.protocol != DS_PROTOCOL_EMMC &&
            (emmc == NULL || emmc->identity_error == 0))
            collect_smart(&report->disk, deadline);
    }
    assess(report, emmc);
    return 0;
}

int ds_probe_v1(const ds_options *options, ds_report *report)
{
    return probe(options, report, NULL);
}

int ds_probe_v2(const ds_options *options, ds_report_v2 *report)
{
    return report == NULL ? EINVAL : probe(options, &report->base, &report->emmc);
}
