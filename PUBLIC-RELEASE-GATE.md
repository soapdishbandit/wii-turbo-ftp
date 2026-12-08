# Community testing and binary release checklist
- Public candidate removes a local game-specific read-only HDD warmup; community hardware testing is pending; maintainer approved experimental binary distribution.
- Validate safe shutdown/native networking and recovery on missing/ambiguous wireless profiles, SD-only and more adapters.
- Review all FTP SITE lab commands, mutation/path handling, untrusted-client rejection and error paths. Experimental commands are still present; limit to trusted LAN.
- Upstream libogc2, wiiuse (GPL linking exception), RTEMS, lwIP, libdvm/FatFs, bte and toolchain notices collected; pinned dependency sources supplied with release. Further independent license review welcome.
- No private configuration, ROMs, logs, credentials, build artifacts or original personal binary included in source staging. Owner approved a community-testing binary release. No production-readiness claim.
