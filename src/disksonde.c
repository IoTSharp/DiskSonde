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

static int64_t monotonic_milliseconds(void)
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

static void collect_disk(const ds_options *options, ds_disk *disk, int64_t deadline)
{
    const int result = target_device(options, disk->device);
    if (result != 0) {
        disk->device[0] = '\0';
        disk->smart_error = result;
        disk->smart_state = options->device == NULL ? DS_PROBE_UNAVAILABLE : DS_PROBE_ERROR;
        return;
    }

    disk->protocol = options->protocol == DS_PROTOCOL_AUTO ?
        guess_protocol(disk->device) : options->protocol;
    const int64_t now = monotonic_milliseconds();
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

static void assess(ds_report *report)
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

    if (kernel->ata_crc || kernel->ata_reset || kernel->nvme_reset)
        findings |= DS_FINDING_KERNEL_LINK;
    if (kernel->block_io)
        findings |= DS_FINDING_KERNEL_IO;
    if (kernel->fs_error || kernel->read_only_remount)
        findings |= DS_FINDING_KERNEL_FILESYSTEM;
    if (kernel->state != DS_PROBE_OK || kernel->truncated)
        findings |= DS_FINDING_KERNEL_UNAVAILABLE;

    if (disk->smart_state != DS_PROBE_OK || disk->smart_health == DS_HEALTH_UNKNOWN)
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
        DS_FINDING_KERNEL_IO | DS_FINDING_KERNEL_FILESYSTEM | DS_FINDING_SMART_HEALTH;
    const uint32_t unavailable = DS_FINDING_FILESYSTEM_UNAVAILABLE |
        DS_FINDING_KERNEL_UNAVAILABLE | DS_FINDING_SMART_UNAVAILABLE;
    report->findings = findings;
    if (findings & critical)
        report->severity = DS_CRITICAL;
    else if (findings & ~unavailable)
        report->severity = DS_WARNING;
    else
        report->severity = findings != 0 ? DS_UNKNOWN : DS_OK;
}

int ds_probe_v1(const ds_options *options, ds_report *report)
{
    if (options == NULL || report == NULL || options->path == NULL || options->path[0] == '\0' ||
        (options->device != NULL && options->device[0] == '\0') ||
        (options->kernel_log_path != NULL && options->kernel_log_path[0] == '\0') ||
        options->deadline_ms < 100 || options->deadline_ms > 30000 ||
        options->kernel_window_seconds < 1 || options->kernel_window_seconds > 86400 ||
        options->protocol < DS_PROTOCOL_AUTO || options->protocol > DS_PROTOCOL_OTHER)
        return EINVAL;

    memset(report, 0, sizeof *report);
    const int64_t start = monotonic_milliseconds();
    if (start < 0) {
        const int error = errno;
        report->filesystem.error = error;
        report->kernel.error = error;
        report->disk.smart_error = error;
    } else {
        ds_options os_options = *options;
        os_options.deadline_ms /= 3;
        ds_collect_os(&os_options, report);
        collect_disk(options, &report->disk, start + options->deadline_ms);
    }
    assess(report);
    return 0;
}
