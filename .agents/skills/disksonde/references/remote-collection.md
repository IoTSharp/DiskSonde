# Remote DiskSonde collection

Run the steps on the Linux device named by the user. For a one-off diagnosis, use a task-owned staging directory and remove the staged executable after collecting the report. A permanent installation requires a request for that deployment.

## 1. Identify the device and its system

- Resolve the destination and approved account or SSH alias. Use its existing trusted host key and verify the same destination for command execution and file transfer. If the key has changed, verify the replacement through the asset owner before updating the record.
- For an XJETC lane, load `xjetc-toll-remote` and the applicable LaneApp field rules. Resolve the exact lane through the encrypted inventory, use direct SSH, and record current duty status. Apply the lane runner's duty and execution gates when using that runner. Keep routine credentials and raw asset mappings out of local receipts.
- Read `uname -s`, `uname -m` and `uname -r`. When present, read `ID` and `VERSION_ID` from `/etc/os-release` as data. Verify the running userspace ELF class, byte order and machine with `readelf -h /proc/$$/exe` from the remote shell, or use `file -L /proc/$$/exe` if available. On minimal Linux, use `od -An -t u1 -N 52 /proc/$$/exe`. ELF class is at byte offset 4, byte order at 5 and machine at 18–19. For ELF32 ARM, the EABI version is in the high byte of `e_flags` at offsets 36–39, interpreted in the header's byte order. Use `readelf -A` and kernel or CPU evidence to check ARMv7 compatibility when needed. Preserve architecture evidence when the kernel and userspace differ.
- Confirm the actual business data path and that it exists. Prefer the named application data path or verified machine configuration, such as `/EMRC-ETC/DATA` on applicable lanes. Use `findmnt --target "$data_path"` where available to check the mount. Use `--device` only with an independently confirmed mapping.

## 2. Select and verify the executable

| Verified target | Artifact to select |
| --- | --- |
| 32-bit little-endian ARM Linux supporting ARMv7 EABI | Static ARM EABI5 build, such as `out/ai-20261202/arm/disksonde` on the build host. |
| 32-bit x86 Linux | Static i386 build, such as `out/ai-20261202/x86/disksonde`. |
| Native x86-64 or AArch64 Linux | Verified matching static build. Use a 32-bit build only if the target explicitly supports that userspace ABI. |
| Other OS or unconfirmed ABI | Record the identification and missing compatibility evidence. Proceed when a matching build is available for the verified Linux ABI. |

The example paths are recorded build outputs and may be absent from a fresh checkout. Use a known release artifact or build the current source for the verified target using the repository's CMake instructions. Record the version or source commit and the artifact's SHA-256. Use `readelf -h -l -d` or equivalent build evidence to verify its ELF architecture and confirm it has no `PT_INTERP` or `DT_NEEDED` entries. Select a version supporting `--format json` for the workflow below.

## 3. Stage and probe once

1. On the remote host create a unique private directory with `umask 077` and `mktemp -d /tmp/disksonde.XXXXXXXX`. Record its absolute path as soon as it is returned. If that location is mounted `noexec`, use a site-approved executable staging location. Transfer the selected file as `disksonde` using the approved transport, such as SCP. Use the same SSH identity and host-key policy for upload and probe.
2. Compare the remote SHA-256 with the local digest using `sha256sum` or the BusyBox equivalent. If the host has no SHA-256 command, download the staged file to a task-local verification path and compare that digest. Set the verified file's mode to `0700` and check `--help-ai --lang en` or `--help` if compatibility needs confirmation.
3. Run the following on the target. The shell variables are the verified staging directory and business path.

    ```sh
    "$stage/disksonde" --path "$data_path" --format json --deadline-ms 3000
    ```

    Set a transport wall timeout and a target-side process bound. GNU `timeout -k 2s 8s` requests termination after 8 seconds and a forced kill 2 seconds later. On minimal systems, verify the installed BusyBox `timeout` syntax with a harmless command before using it. Where that applet is absent, use the approved runner's target-side watchdog for the specific probe process. The CLI deadline is a collection budget. If a process is blocked in uninterruptible kernel I/O, verify task-owned process exit before recording cleanup. Use an existing authorized account or noninteractive elevation if the target provides it. Otherwise preserve partial evidence and permission errors. On the managed Windows workstation, use PowerShell 7 and send shell syntax through the approved SSH wrapper using a single-quoted here-string. Keep SSH and SCP arguments structured.

4. On the XJETC workstation, an installed DiskSonde lane runner can handle exact asset resolution, duty checks, staging, hash verification, bounded collection and cleanup. Check the runner's supported format before using it. The legacy `Invoke-DiskSondeLane.ps1` captures text. For structured eMMC, use a JSON-capable runner or the same authorized direct SSH path, preserving the duty check and the target-side process bound. Its Bash `run_bounded` and `process_birth` helpers provide the watchdog pattern on lanes without a working `timeout` applet. Choose the path before sampling.

## 4. Recover the evidence and close the task

1. Capture remote stdout directly to a task-local report, with stderr and transport status recorded separately. Keep exit codes `0` through `3` as diagnostic results. `64` indicates invalid parameters. Treat a timeout, interrupted transport, JSON parse error or missing report as incomplete collection, even if the upload succeeded.
2. Parse the report locally and verify that it is a single JSON object with `schema_version: 2`, `sampled_at_utc`, `severity` and the expected target evidence. Preserve the original report, including unavailable sections. Record the resolved target, system and ABI, requested data path, artifact digest, exit code and cleanup status. If an explicitly requested legacy collector produced text, preserve it as text and identify which JSON fields are unavailable.
3. Use a cleanup handler even if collection fails. Delete verified task-owned `disksonde` files by their exact paths, then use `rmdir` on each now-empty staging directory and confirm it is absent. Include any directory abandoned because of `noexec`. Remove any task-local verification copy once its digest has been checked. If the connection drops, make a bounded cleanup attempt on the same verified host and record the retained path if removal cannot be confirmed.
4. Interpret the returned evidence using the skill entrypoint. Include the asset, device, sample time, main findings and any gaps. Link the local receipt or report. Keep reports and transfer copies in the site's approved task workspace.
