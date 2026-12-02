/* DiskSonde v1 public C ABI for Linux storage diagnostics. */
#ifndef DISKSONDE_H
#define DISKSONDE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__GNUC__) || defined(__clang__)
#define DS_PUBLIC __attribute__((visibility("default")))
#else
#define DS_PUBLIC
#endif

enum ds_probe_state { DS_PROBE_UNAVAILABLE = 0, DS_PROBE_OK, DS_PROBE_ERROR };
enum ds_smart_health { DS_HEALTH_UNKNOWN = 0, DS_HEALTH_PASS, DS_HEALTH_FAIL };
enum ds_protocol { DS_PROTOCOL_AUTO = 0, DS_PROTOCOL_ATA, DS_PROTOCOL_NVME, DS_PROTOCOL_OTHER,
    DS_PROTOCOL_EMMC };
enum ds_severity { DS_UNKNOWN = 0, DS_OK, DS_WARNING, DS_CRITICAL };

enum ds_disk_field {
    DS_DISK_REALLOCATED = 1u << 0,
    DS_DISK_RESERVED_USED = 1u << 1,
    DS_DISK_RUNTIME_BAD = 1u << 2,
    DS_DISK_UNCORRECTABLE = 1u << 3,
    DS_DISK_CRC = 1u << 4,
    DS_DISK_POWER_HOURS = 1u << 5,
    DS_DISK_PENDING = 1u << 6,
    DS_DISK_OFFLINE_UNCORRECTABLE = 1u << 7,
    DS_DISK_TEMPERATURE = 1u << 8,
    DS_DISK_ATA_PHY_ICRC = 1u << 9,
    DS_DISK_ATA_PHY_COMRESET = 1u << 10,
    DS_DISK_ATA_ERROR_LOG = 1u << 11,
    DS_DISK_NVME_WARNING = 1u << 12,
    DS_DISK_NVME_MEDIA = 1u << 13,
    DS_DISK_NVME_SPARE = 1u << 14,
    DS_DISK_NVME_SPARE_THRESHOLD = 1u << 15,
    DS_DISK_NVME_USED = 1u << 16,
    DS_DISK_NVME_ERROR_LOG = 1u << 17,
    DS_DISK_LINK_SPEED = 1u << 18
};

enum ds_finding {
    DS_FINDING_READ_ONLY = 1u << 0,
    DS_FINDING_LOW_SPACE = 1u << 1,
    DS_FINDING_LOW_INODES = 1u << 2,
    DS_FINDING_KERNEL_LINK = 1u << 3,
    DS_FINDING_KERNEL_IO = 1u << 4,
    DS_FINDING_KERNEL_FILESYSTEM = 1u << 5,
    DS_FINDING_SMART_HEALTH = 1u << 6,
    DS_FINDING_MEDIA = 1u << 7,
    DS_FINDING_LINK_HISTORY = 1u << 8,
    DS_FINDING_FILESYSTEM_UNAVAILABLE = 1u << 9,
    DS_FINDING_KERNEL_UNAVAILABLE = 1u << 10,
    DS_FINDING_SMART_UNAVAILABLE = 1u << 11,
    DS_FINDING_NO_SPACE = 1u << 12,
    DS_FINDING_NO_INODES = 1u << 13,
    DS_FINDING_EMMC_HEALTH_UNAVAILABLE = 1u << 14,
    DS_FINDING_EMMC_WEAR = 1u << 15,
    DS_FINDING_EMMC_WEAR_EXCEEDED = 1u << 16,
    DS_FINDING_EMMC_SPARE_WARNING = 1u << 17,
    DS_FINDING_EMMC_SPARE_URGENT = 1u << 18,
    DS_FINDING_EMMC_READ_ONLY = 1u << 19,
    DS_FINDING_EMMC_FILESYSTEM_HISTORY = 1u << 20,
    DS_FINDING_EMMC_HOST_HISTORY = 1u << 21
};

typedef struct ds_options {
    const char *path;
    const char *device;
    const char *kernel_log_path;
    uint32_t deadline_ms;
    uint32_t kernel_window_seconds;
    int32_t protocol;
} ds_options;

typedef struct ds_filesystem {
    int32_t state, error, read_only;
    uint64_t capacity_bytes, available_bytes, inodes, free_inodes;
    char device[128];
    char type[32];
} ds_filesystem;

typedef struct ds_kernel {
    int32_t state, error, truncated;
    uint32_t records, ata_crc, ata_reset, block_io, fs_error, read_only_remount, nvme_reset;
} ds_kernel;

typedef struct ds_disk {
    int32_t smart_state, smart_error, smart_health, protocol;
    uint64_t available;
    uint64_t reallocated, reserved_used, runtime_bad, uncorrectable, crc, power_hours;
    uint64_t pending, offline_uncorrectable, ata_phy_icrc, ata_phy_comreset, ata_error_log;
    uint64_t nvme_media, nvme_error_log;
    uint32_t nvme_warning, nvme_spare, nvme_spare_threshold, nvme_used, link_speed_mbps;
    int32_t temperature_c;
    char device[128];
    char model[64];
} ds_disk;

typedef struct ds_report {
    int32_t severity;
    uint32_t findings;
    ds_filesystem filesystem;
    ds_kernel kernel;
    ds_disk disk;
} ds_report;

enum ds_emmc_source {
    DS_EMMC_SOURCE_NONE = 0, DS_EMMC_SOURCE_IOCTL, DS_EMMC_SOURCE_SYSFS,
    DS_EMMC_SOURCE_DEBUGFS
};

enum ds_emmc_field {
    DS_EMMC_MANFID = 1u << 0,
    DS_EMMC_OEMID = 1u << 1,
    DS_EMMC_CAPACITY = 1u << 2,
    DS_EMMC_READ_ONLY = 1u << 3,
    DS_EMMC_REMOVABLE = 1u << 4,
    DS_EMMC_LOGICAL_BLOCK = 1u << 5,
    DS_EMMC_PHYSICAL_BLOCK = 1u << 6,
    DS_EMMC_ERASE_SIZE = 1u << 7,
    DS_EMMC_BLOCK_STATS = 1u << 8,
    DS_EMMC_EXT_CSD_REV = 1u << 9,
    DS_EMMC_PRE_EOL = 1u << 10,
    DS_EMMC_LIFE_A = 1u << 11,
    DS_EMMC_LIFE_B = 1u << 12,
    DS_EMMC_SEC_COUNT = 1u << 13,
    DS_EMMC_EXT_CSD_FIRMWARE = 1u << 14,
    DS_EMMC_VENDOR_HEALTH = 1u << 15,
    DS_EMMC_EXT4_ERRORS = 1u << 16,
    DS_EMMC_EXT4_FIRST_ERROR = 1u << 17,
    DS_EMMC_EXT4_LAST_ERROR = 1u << 18,
    DS_EMMC_EXT4_LIFETIME_WRITE = 1u << 19,
    DS_EMMC_EXT4_SESSION_WRITE = 1u << 20,
    DS_EMMC_HOST_CMD_CRC = 1u << 21,
    DS_EMMC_HOST_DATA_CRC = 1u << 22,
    DS_EMMC_HOST_CMD_TIMEOUT = 1u << 23,
    DS_EMMC_HOST_DATA_TIMEOUT = 1u << 24,
    DS_EMMC_HOST_ADMA = 1u << 25,
    DS_EMMC_BUS_CLOCK = 1u << 26,
    DS_EMMC_BUS_WIDTH = 1u << 27,
    DS_EMMC_DEVICE_TYPE = 1u << 28,
    DS_EMMC_HS_TIMING = 1u << 29
};

/* Only fields selected by available have numeric evidence. Zero can be a
 * real count or a defined register encoding. Empty strings are unavailable. */
typedef struct ds_emmc {
    int32_t identity_state, identity_error, health_state, health_error, health_source, ioctl_error;
    uint32_t available, manfid, oemid, read_only, removable;
    uint32_t logical_block_bytes, physical_block_bytes, erase_bytes, bus_width;
    uint32_t ext_csd_rev, ext_csd_device_type, ext_csd_hs_timing, pre_eol, life_a, life_b;
    uint64_t capacity_bytes, ext_csd_sectors, bus_clock_hz;
    uint64_t read_ios, write_ios, read_sectors, write_sectors;
    uint64_t ext4_errors, ext4_first_error_epoch, ext4_last_error_epoch;
    uint64_t ext4_lifetime_write_kib, ext4_session_write_kib;
    uint64_t host_cmd_crc, host_data_crc, host_cmd_timeout, host_data_timeout, host_adma;
    uint32_t log_crc, log_timeout, log_reset, log_block_io, log_fs_error, log_ro_remount;
    uint32_t log_journal_replay, log_clock_warning;
    char card_type[16], product[64], manufacturer[32], date[24];
    char cid_hwrev[24], sysfs_fwrev[24], cid_prv[24];
    char firmware_hex[17], vendor_health_hex[65], mmc_host[32];
    char controller[96], controller_driver[64], block_driver[32], partition[64], timing[64];
    char mount_point[256];
} ds_emmc;

typedef struct ds_report_v2 {
    ds_report base;
    ds_emmc emmc;
} ds_report_v2;

/* Defaults: /, auto device, live kernel log, 3000 ms and a 900 s log window. */
DS_PUBLIC void ds_options_init_v1(ds_options *options);

/* Collect a snapshot. Returns zero for a report, or EINVAL for invalid arguments.
 * Probe state, positive errno values and findings convey partial results.
 * Call on a worker thread. Kernel-managed I/O may outlive the userspace budget. */
DS_PUBLIC int ds_probe_v1(const ds_options *options, ds_report *report);

/* Same options, with an additional eMMC protocol and target-scoped evidence. */
DS_PUBLIC int ds_probe_v2(const ds_options *options, ds_report_v2 *report);
DS_PUBLIC const char *ds_finding_message_zh_v2(uint32_t finding);

/* Single DS_FINDING_* bit. Returns an immutable UTF-8 message or NULL. */
DS_PUBLIC const char *ds_finding_message_zh_v1(uint32_t finding);

#ifdef __cplusplus
}
#endif

#endif
