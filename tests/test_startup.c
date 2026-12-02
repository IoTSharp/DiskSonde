/* Exercise the public startup API against a bounded, sanitized kernel replay. */
#include "disksonde.h"

#include <errno.h>
#include <stdio.h>

#define CHECK(condition) do { \
    if (!(condition)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); return 1; } \
} while (0)

int main(int argc, char **argv)
{
    CHECK(argc == 3);

    ds_options options;
    ds_report report;
    ds_options_init_v1(&options);
    CHECK(ds_probe_v1(NULL, &report) == EINVAL);
    options.path = ".";
    options.device = "/dev/disksonde-nonexistent-test-device";
    options.kernel_log_path = argv[1];

    CHECK(ds_probe_v1(&options, &report) == 0);
    CHECK(report.filesystem.state == DS_PROBE_OK);
    CHECK(report.kernel.state == DS_PROBE_OK);
    CHECK(report.kernel.ata_crc >= 1 && report.kernel.ata_reset >= 1);
    CHECK(report.findings & DS_FINDING_KERNEL_LINK);
    CHECK(!(report.findings & DS_FINDING_KERNEL_FILESYSTEM));
    CHECK(report.findings & DS_FINDING_SMART_UNAVAILABLE);
    CHECK(report.severity >= DS_WARNING);
    CHECK(ds_finding_message_zh_v1(DS_FINDING_KERNEL_LINK) != NULL);

    options.kernel_log_path = argv[2];
    CHECK(ds_probe_v1(&options, &report) == 0);
    CHECK(report.kernel.state == DS_PROBE_OK);
    const uint32_t fs_findings = DS_FINDING_READ_ONLY | DS_FINDING_LOW_SPACE |
        DS_FINDING_LOW_INODES | DS_FINDING_NO_SPACE | DS_FINDING_NO_INODES;
    CHECK((report.findings & ~fs_findings) == DS_FINDING_SMART_UNAVAILABLE);
    if ((report.findings & fs_findings) == 0)
        CHECK(report.severity == DS_UNKNOWN);

    options.path = "/disksonde-nonexistent-test-path";
    CHECK(ds_probe_v1(&options, &report) == 0);
    CHECK(report.findings & DS_FINDING_FILESYSTEM_UNAVAILABLE);
    CHECK(report.severity == DS_UNKNOWN);
    return 0;
}
