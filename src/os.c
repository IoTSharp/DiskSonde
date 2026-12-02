/*
 * Linux 文件系统和内核存储故障采集。
 * 2026-12-02 首次实现，采集目标路径所属挂载和内核存储错误计数。
 * 2026-12-02 增加 eMMC 定向日志计数及旧内核文件系统容量读取。
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "internal.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

enum {
    MOUNT_LINE_LIMIT = 8192,
    MOUNT_RECORD_LIMIT = 8192,
    KERNEL_LINE_LIMIT = 8192,
    KERNEL_RECORD_LIMIT = 32768,
    SAVED_LOG_BYTE_LIMIT = 4 * 1024 * 1024
};

/* 一个日志窗口同时供 v1 全主机计数和 v2 目标盘计数使用。 */
typedef struct {
    ds_kernel *kernel;
    ds_emmc *emmc;
    const char *disk_name;
} kernel_scan;

/* printk 时间戳和扫描预算都用单调时间，避免系统校时影响判断。 */
static uint64_t monotonic_us(void)
{
    struct timespec now = {0};
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * UINT64_C(1000000) + (uint64_t)now.tv_nsec / UINT64_C(1000);
}

static uint64_t filesystem_bytes(uint64_t blocks, uint64_t block_size)
{
    return block_size != 0 && blocks > UINT64_MAX / block_size
        ? UINT64_MAX : blocks * block_size;
}

/* mountinfo 按八进制转义空格、换行和反斜杠。 */
static void decode_mount_name(char *field)
{
    size_t from = 0;
    size_t to = 0;

    for (; from < MOUNT_LINE_LIMIT && field[from] != '\0'; ++from) {
        if (field[from] == '\\' && field[from + 1] >= '0' && field[from + 1] <= '3' &&
            field[from + 2] >= '0' && field[from + 2] <= '7' &&
            field[from + 3] >= '0' && field[from + 3] <= '7') {
            field[to++] = (char)((field[from + 1] - '0') * 64 +
                                 (field[from + 2] - '0') * 8 + field[from + 3] - '0');
            from += 3;
        } else {
            field[to++] = field[from];
        }
    }
    field[to] = '\0';
}

static int contains_path(const char *mountpoint, size_t length, const char *path)
{
    return strncmp(mountpoint, path, length) == 0 &&
           (length == 1 || path[length] == '/' || path[length] == '\0');
}

/* 同一设备可以绑定到多个路径，优先使用覆盖目标目录的最深挂载。 */
static void read_mount_info(const char *path, dev_t device, uint64_t cutoff,
                            ds_filesystem *filesystem, ds_emmc *emmc)
{
    char line[MOUNT_LINE_LIMIT];
    char device_id[2 * 11 + 2];
    size_t best_length = 0;
    int split_line = 0;
    FILE *mounts = fopen("/proc/self/mountinfo", "re");

    if (mounts == NULL) {
        return;
    }
    (void)snprintf(device_id, sizeof(device_id), "%u:%u", major(device), minor(device));
    for (unsigned records = 0; records < MOUNT_RECORD_LIMIT && monotonic_us() < cutoff; ++records) {
        if (fgets(line, (int)sizeof(line), mounts) == NULL) {
            break;
        }

        const int full_line = strchr(line, '\n') != NULL;
        if (!full_line || split_line) {
            split_line = !full_line;
            continue;
        }

        char *const separator = strstr(line, " - ");
        if (separator == NULL) {
            continue;
        }
        *separator = '\0';

        char *resume = NULL;
        (void)strtok_r(line, " ", &resume);
        (void)strtok_r(NULL, " ", &resume);
        const char *mount_device = strtok_r(NULL, " ", &resume);
        (void)strtok_r(NULL, " ", &resume);
        char *mountpoint = strtok_r(NULL, " ", &resume);
        if (mount_device == NULL || mountpoint == NULL || strcmp(mount_device, device_id) != 0) {
            continue;
        }

        decode_mount_name(mountpoint);
        const size_t length = strlen(mountpoint);
        if (length == 0 || length < best_length || !contains_path(mountpoint, length, path)) {
            continue;
        }

        const char *type = strtok_r(separator + 3, " ", &resume);
        char *source = strtok_r(NULL, " ", &resume);
        if (type != NULL && source != NULL) {
            best_length = length;
            decode_mount_name(source);
            if (emmc != NULL && emmc->partition[0] != '\0') {
                emmc->mount_point[0] = '\0';
                if (length < sizeof(emmc->mount_point))
                    memcpy(emmc->mount_point, mountpoint, length + 1);
            }
            (void)snprintf(filesystem->type, sizeof(filesystem->type), "%s", type);
            filesystem->device[0] = '\0';
            if (strncmp(source, "/dev/", 5) == 0 && strlen(source) < sizeof(filesystem->device)) {
                (void)snprintf(filesystem->device, sizeof(filesystem->device), "%s", source);
            }
        }
    }
    (void)fclose(mounts);
}

/* Linux 3.12 之前的 fstatfs 不接受 O_PATH，通过同一文件描述符读取。 */
static int read_filesystem_usage(int fd, const char *fd_path, struct statvfs *usage)
{
    const int result = fstatvfs(fd, usage);
    if (result == -1 && errno == EBADF) {
        return statvfs(fd_path, usage);
    }
    return result;
}

static void collect_filesystem(const char *path, uint64_t cutoff,
                               ds_filesystem *filesystem, ds_emmc *emmc)
{
    struct stat link;
    struct statvfs usage;
    const int fd = open(path, O_PATH | O_CLOEXEC);

    if (fd < 0) {
        filesystem->state = DS_PROBE_ERROR;
        filesystem->error = errno;
    } else {
        char fd_path[32];
        (void)snprintf(fd_path, sizeof(fd_path), "/proc/self/fd/%d", fd);
        if (fstat(fd, &link) == -1 || read_filesystem_usage(fd, fd_path, &usage) == -1) {
            filesystem->state = DS_PROBE_ERROR;
            filesystem->error = errno;
        } else {
            const uint64_t block_size = usage.f_frsize != 0 ? usage.f_frsize : usage.f_bsize;
            filesystem->state = DS_PROBE_OK;
            filesystem->read_only = (usage.f_flag & ST_RDONLY) != 0;
            filesystem->capacity_bytes = filesystem_bytes(usage.f_blocks, block_size);
            filesystem->available_bytes = filesystem_bytes(usage.f_bavail, block_size);
            filesystem->inodes = usage.f_files;
            filesystem->free_inodes = usage.f_favail;

            char resolved[PATH_MAX + 1];
            const ssize_t length = readlink(fd_path, resolved, sizeof(resolved) - 1);
            if (length > 0 && (size_t)length < sizeof(resolved) - 1) {
                resolved[length] = '\0';
                read_mount_info(resolved, link.st_dev, cutoff, filesystem, emmc);
            }
        }
        (void)close(fd);
    }
}

static int has_ata_prefix(const char *message)
{
    const char *candidate = message;
    int found = 0;
    for (unsigned offset = 0; offset < KERNEL_LINE_LIMIT && *candidate != '\0'; ++offset) {
        if ((candidate == message || candidate[-1] == ' ' || candidate[-1] == '\t') &&
            strncmp(candidate, "ata", 3) == 0 && candidate[3] >= '0' && candidate[3] <= '9') {
            found = 1;
            break;
        }
        ++candidate;
    }
    return found;
}

/* 驱动节点名可以含连字符和点，分区后缀限于 p 后接十进制数字。 */
static int name_character(unsigned char c)
{
    return isalnum(c) || c == '-' || c == '_' || c == '.';
}

/* 按设备名归属日志，避免 mmc0 匹配 mmc01，或 mmcblk0 混入 mmcblk01。 */
static int record_names_device(const char *message, const char *name, int partitions)
{
    const size_t name_length = strlen(name);
    const char *search = message;
    int found = 0;

    for (size_t candidates = 0; name_length != 0 && candidates < KERNEL_LINE_LIMIT; ++candidates) {
        const char *match = strstr(search, name);
        if (match == NULL) {
            break;
        }
        const char *end = match + name_length;
        if (partitions && end[0] == 'p' && end[1] >= '0' && end[1] <= '9') {
            end += 1 + strspn(end + 1, "0123456789");
        }
        if ((match == message || !name_character((unsigned char)match[-1])) &&
            !name_character((unsigned char)*end)) {
            found = 1;
            break;
        }
        search = match + 1;
    }
    return found;
}

/* MMC 记录每类按行计数。EILSEQ 可代表 CRC 或同类传输协议错误。 */
static void classify_emmc_record(const char *message, const kernel_scan *scan,
                                 int block_io, int fs_error, int ro_remount, int ext)
{
    ds_emmc *emmc = scan->emmc;
    const int disk_match = record_names_device(message, scan->disk_name, 1);
    const int controller_match = record_names_device(message, emmc->controller, 0);
    if (disk_match || controller_match || record_names_device(message, emmc->mmc_host, 0)) {
        const int crc = strcasestr(message, "CRC error") != NULL ||
                        strcasestr(message, "CRC mismatch") != NULL ||
                        strcasestr(message, "bad CRC") != NULL ||
                        record_names_device(message, "-84", 0);
        const int timeout = strcasestr(message, "timed out") != NULL ||
                            strcasestr(message, "timeout waiting") != NULL ||
                            strcasestr(message, "command timeout") != NULL ||
                            strcasestr(message, "cmd timeout") != NULL ||
                            strcasestr(message, "data timeout") != NULL ||
                            record_names_device(message, "-110", 0);
        const int reset = strcasestr(message, "resetting") != NULL ||
                          strcasestr(message, "reset controller") != NULL ||
                          strcasestr(message, "reset failed") != NULL ||
                          (strcasestr(message, "reset 0x") != NULL &&
                           strcasestr(message, "never completed") != NULL);
        emmc->log_crc += (uint32_t)crc;
        emmc->log_timeout += (uint32_t)timeout;
        emmc->log_reset += (uint32_t)reset;

        if (disk_match) {
            const int transfer_error = strcasestr(message, "transferring data") != NULL &&
                                       strcasestr(message, "error") != NULL;
            emmc->log_block_io += (uint32_t)(block_io || transfer_error);
            emmc->log_fs_error += (uint32_t)fs_error;
            emmc->log_ro_remount += (uint32_t)ro_remount;
            if (ext && (strcasestr(message, "recovery complete") != NULL ||
                        strcasestr(message, "recovery required") != NULL ||
                        strcasestr(message, "recovering journal") != NULL ||
                        strcasestr(message, "orphan inodes deleted") != NULL ||
                        strcasestr(message, "orphan inode deleted") != NULL)) {
                ++emmc->log_journal_replay;
            }
        }
        if ((controller_match && strstr(message, "failed to get hpclk_mmc") != NULL) ||
            (disk_match && ext &&
             (strcasestr(message, "mount time is in the future") != NULL ||
              strcasestr(message, "write time is in the future") != NULL))) {
            ++emmc->log_clock_warning;
        }
    }
}

/* 只有实际错误或重挂载记录贡献计数，常规启动信息和挂载选项忽略。 */
static void classify_record(const char *message, const kernel_scan *scan)
{
    ds_kernel *kernel = scan->kernel;
    ++kernel->records;
    const int bad_crc = strstr(message, "BadCRC") != NULL ||
                        strstr(message, "interface CRC error") != NULL;
    const int link_reset = strstr(message, "resetting link") != NULL;
    if ((bad_crc || link_reset) && has_ata_prefix(message)) {
        if (bad_crc) {
            ++kernel->ata_crc;
        }
        if (link_reset) {
            ++kernel->ata_reset;
        }
    }

    const int block_io = strstr(message, "I/O error, dev ") != NULL ||
                         strstr(message, "Buffer I/O error on dev ") != NULL ||
                         strstr(message, "device offline error, dev ") != NULL ||
                         strstr(message, "critical medium error, dev ") != NULL;
    kernel->block_io += (uint32_t)block_io;

    const int ext = strstr(message, "EXT4-fs") != NULL ||
                    strstr(message, "EXT3-fs") != NULL || strstr(message, "EXT2-fs") != NULL;
    const int fs_error = strstr(message, "EXT4-fs error") != NULL ||
                         strstr(message, "EXT3-fs error") != NULL ||
                         strstr(message, "EXT2-fs error") != NULL ||
                         strstr(message, "BTRFS error") != NULL ||
                         (strstr(message, "XFS (") != NULL &&
                          (strstr(message, "Metadata corruption detected") != NULL ||
                           strstr(message, "log I/O error") != NULL)) ||
                         (strstr(message, "F2FS-fs") != NULL && strstr(message, "I/O error") != NULL);
    kernel->fs_error += (uint32_t)fs_error;

    const int ro_remount = ext && (strstr(message, "Remounting filesystem read-only") != NULL ||
                                   strstr(message, "re-mounted read-only") != NULL);
    kernel->read_only_remount += (uint32_t)ro_remount;

    if (strstr(message, "nvme ") != NULL &&
        (strstr(message, "reset controller") != NULL ||
         strstr(message, "resetting controller") != NULL ||
         strstr(message, "controller is down; will reset") != NULL ||
         strstr(message, "aborting reset") != NULL ||
         strstr(message, "controller reset failed") != NULL)) {
        ++kernel->nvme_reset;
    }

    if (scan->emmc != NULL) {
        classify_emmc_record(message, scan, block_io, fs_error, ro_remount, ext);
    }
}

/* /dev/kmsg 记录格式为 priority,sequence,monotonic_us,flags;message。 */
static void classify_kmsg(char *line, uint64_t oldest, const kernel_scan *scan)
{
    char *sequence = strchr(line, ',');
    char *timestamp = sequence != NULL ? strchr(sequence + 1, ',') : NULL;
    const char *message = timestamp != NULL ? strchr(timestamp + 1, ';') : NULL;
    if (message != NULL && timestamp[1] >= '0' && timestamp[1] <= '9') {
        char *end = NULL;
        errno = 0;
        const uint64_t time = strtoull(timestamp + 1, &end, 10);
        if (errno == 0 && end != timestamp + 1 && *end == ',' && time >= oldest) {
            classify_record(message + 1, scan);
        }
    }
}

static void collect_live_kernel(int fd, uint32_t window_seconds, uint64_t cutoff, const kernel_scan *scan)
{
    ds_kernel *kernel = scan->kernel;
    char record[KERNEL_LINE_LIMIT];
    const uint64_t now = monotonic_us();
    const uint64_t window = (uint64_t)window_seconds * UINT64_C(1000000);
    const uint64_t oldest = now > window ? now - window : 0;
    unsigned reads = 0;

    for (; reads < KERNEL_RECORD_LIMIT && monotonic_us() < cutoff; ++reads) {
        const ssize_t length = read(fd, record, sizeof(record) - 1);
        if (length > 0) {
            record[length] = '\0';
            char *const end_message = strchr(record, '\n');
            if (end_message != NULL) {
                *end_message = '\0';
            }
            classify_kmsg(record, oldest, scan);
        } else if (length == 0 || errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        } else if (errno == EPIPE) {
            kernel->truncated = 1;
        } else if (errno != EINTR) {
            kernel->state = DS_PROBE_ERROR;
            kernel->error = errno;
            break;
        }
    }
    if (reads == KERNEL_RECORD_LIMIT || monotonic_us() >= cutoff) {
        kernel->truncated = 1;
    }
}

/* 保存日志没有统一的时钟字段，按调用方提供的文件范围读取。 */
static void collect_saved_kernel(int fd, uint64_t cutoff, const kernel_scan *scan)
{
    ds_kernel *kernel = scan->kernel;
    struct stat file;
    if (fstat(fd, &file) == -1) {
        kernel->state = DS_PROBE_ERROR;
        kernel->error = errno;
        return;
    }
    if (!S_ISREG(file.st_mode) &&
        !(S_ISCHR(file.st_mode) && major(file.st_rdev) == 1 && minor(file.st_rdev) == 3)) {
        kernel->state = DS_PROBE_ERROR;
        kernel->error = EINVAL;
        return;
    }

    char chunk[4096];
    char line[KERNEL_LINE_LIMIT];
    size_t total = 0;
    size_t used = 0;
    unsigned reads = 0;
    int overflow = 0;

    for (; reads < KERNEL_RECORD_LIMIT && total < SAVED_LOG_BYTE_LIMIT &&
            kernel->records < KERNEL_RECORD_LIMIT &&
            monotonic_us() < cutoff; ++reads) {
        const ssize_t length = read(fd, chunk, sizeof(chunk));
        if (length < 0 && errno == EINTR) {
            continue;
        }
        if (length < 0) {
            kernel->state = DS_PROBE_ERROR;
            kernel->error = errno;
            break;
        }
        if (length == 0) {
            if (used > 0 && !overflow) {
                line[used] = '\0';
                classify_record(line, scan);
            }
            break;
        }

        total += (size_t)length;
        for (ssize_t index = 0; index < length && kernel->records < KERNEL_RECORD_LIMIT; ++index) {
            if (chunk[index] == '\n') {
                if (!overflow) {
                    line[used] = '\0';
                    classify_record(line, scan);
                }
                used = 0;
                overflow = 0;
            } else if (used < sizeof(line) - 1) {
                line[used++] = chunk[index];
            } else {
                overflow = 1;
                kernel->truncated = 1;
            }
        }
    }
    if (reads == KERNEL_RECORD_LIMIT || kernel->records == KERNEL_RECORD_LIMIT ||
        total >= SAVED_LOG_BYTE_LIMIT || monotonic_us() >= cutoff) {
        kernel->truncated = 1;
    }
}

/* 路径属性与日志各自保留状态和 errno，eMMC 计数沿用同一日志窗口。 */
void ds_collect_os_v2(const ds_options *options, ds_report *report, ds_emmc *emmc)
{
    const uint64_t cutoff = monotonic_us() + (uint64_t)options->deadline_ms * UINT64_C(1000);
    const int live = options->kernel_log_path == NULL;
    const char *log_path = live ? "/dev/kmsg" : options->kernel_log_path;
    ds_kernel *kernel = &report->kernel;
    const char *separator = strrchr(report->disk.device, '/');
    const kernel_scan scan = {
        .kernel = kernel,
        .emmc = emmc != NULL && emmc->identity_state == DS_PROBE_OK ? emmc : NULL,
        .disk_name = separator != NULL ? separator + 1 : report->disk.device
    };

    collect_filesystem(options->path, cutoff, &report->filesystem, emmc);
    if (monotonic_us() >= cutoff) {
        kernel->state = DS_PROBE_UNAVAILABLE;
        kernel->error = ETIMEDOUT;
        return;
    }

    const int fd = open(log_path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) {
        const int error = errno;
        kernel->state = live && (error == EACCES || error == EPERM || error == ENOENT || error == ENODEV)
            ? DS_PROBE_UNAVAILABLE : DS_PROBE_ERROR;
        kernel->error = error;
        return;
    }

    kernel->state = DS_PROBE_OK;
    if (live) {
        collect_live_kernel(fd, options->kernel_window_seconds, cutoff, &scan);
    } else {
        collect_saved_kernel(fd, cutoff, &scan);
    }
    (void)close(fd);
}

/* v1 仅提供原有全主机日志计数。 */
void ds_collect_os(const ds_options *options, ds_report *report)
{
    ds_collect_os_v2(options, report, NULL);
}
