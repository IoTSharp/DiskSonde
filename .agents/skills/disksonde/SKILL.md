---
name: disksonde
description: Use DiskSonde to diagnose Linux storage on a known host or interpret a saved DiskSonde report. Covers eMMC wear and spare blocks, ATA and NVMe health, mount capacity, read-only state, and kernel storage errors via the DiskSonde MCP tool or CLI.
---

# DiskSonde

1. Identify the Linux host and the actual business data directory. For a lane, use the confirmed directory, often `/EMRC-ETC/DATA`. Let DiskSonde infer the device unless its mapping has already been verified. The MCP process collects from the Linux host where it runs.
2. If the tool is available, call `disksonde_probe` with `{"path":"/EMRC-ETC/DATA","deadline_ms":3000}`, replacing the path with the confirmed one. Read `structuredContent` or parse the JSON in the result's text item. With CLI access, run `disksonde --path /EMRC-ETC/DATA --format json --deadline-ms 3000`. Keep stdout for diagnostic exit codes 0 through 3. Exit 64 indicates an argument error. The executable has `--help-ai --lang en` and `--help-ai --lang zh`.
3. Verify `schema_version`, `sampled_at_utc`, device and mount. Compare `severity` and `findings` with each source's state, errno and log truncation. JSON `null` indicates unavailable evidence. A zero count covers the sampled source and scope.
4. Report active I/O or filesystem errors independently from wear and historical counters. The host-wide `kernel` section can include other disks. Use `emmc.log` to attribute MMC log records to the selected device. The eMMC A/B value `0x00` is undefined and `0x0B` exceeds estimated life. Interpret PRE_EOL separately. Host write counts cannot establish physical NAND erase cycles or remaining days. Preserve these gaps in the conclusion.

Use `kernel_log` or `--kernel-log` for a saved Linux kernel log. The report's log scope and truncation describe the portion actually read. Use the collector's errno and evidence source when permissions or interfaces limit a live probe. Keep sampling to the requested host and path. A storage diagnosis does not authorize changing mounts, restarting the host, or running a write test.
