---
name: disksonde
description: Run DiskSonde storage diagnostics locally, through MCP, or on a specified remote Linux device. For remote collection, identify the system, select and verify a matching static executable, upload it, collect the report and bring it back for diagnosis. Also interprets existing eMMC, ATA, and NVMe reports.
---

# DiskSonde

## Choose the collection route

- **Remote device or lane.** Use the specified destination and its approved transport. Follow [remote collection](references/remote-collection.md) through system identification, artifact selection and verification, upload, one bounded probe, local report capture and remote cleanup. Then interpret the returned report.
- **Local Linux or an MCP server already running on the target.** Call `disksonde_probe` with the confirmed business path, for example `{"path":"/EMRC-ETC/DATA","deadline_ms":3000}`. Read `structuredContent` or parse the tool's text JSON. For CLI access, use `disksonde --path /EMRC-ETC/DATA --format json --deadline-ms 3000` and retain stdout for diagnostic exit codes 0 through 3. Exit 64 indicates invalid arguments. The process samples its own Linux host.
- **Saved report or saved kernel log.** Interpret the report as captured. Use `kernel_log` or `--kernel-log` when replay is requested. Retain the saved log's scope and truncation status.

## Interpret the report

1. Verify `schema_version`, `sampled_at_utc`, device and filesystem. Compare `severity` and `findings` with each source's state, errno and log truncation. JSON `null` indicates unavailable evidence. A zero count covers the sampled source and scope.
2. Report runtime I/O and filesystem errors alongside wear, spare-block status, and historical counters. For MMC, use `emmc.log` to attribute events to the disk. A/B `0x00` is undefined and `0x0B` exceeds estimated life. Interpret PRE_EOL independently. Host write counts describe host I/O. Establish physical NAND erase counts or remaining days only from separate verified evidence.
3. Use `disksonde --help-ai --lang en` or `--help-ai --lang zh` to check the executable's options. Report the host, business path, device, sampling time, findings and missing evidence. A remote collection receipt also includes the artifact digest and cleanup outcome.
