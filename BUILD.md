# Build the public candidate
Requires Docker and Git. Use the pinned libogc2 container and matching upstream headers. From the repository root:

```sh
git clone https://github.com/extremscorner/libogc2.git ../libogc2
git -C ../libogc2 checkout f7926cef2432e623d18b03828007253d170ecc95
docker run --rm --user "$(id -u):$(id -g)" -v "$PWD:/src" -v "$PWD/../libogc2:/ogc-src:ro" -w /src ghcr.io/extremscorner/libogc2@sha256:e7c2093941b8c78a64d9b958488fc7fb05e081f2ba5abee5ba6f2b6a5dc4efbe sh -c 'make all && make -C examples/turboftp'
```
Output: examples/turboftp/wiieth-turboftp.dol. A build success is not a hardware validation. The owner-tested personal 1.0.0 and this public candidate differ in the removal of a local game-specific read-only disk warmup and version labels.

## Isolated Windows build (CIDR test edition)

The local helpers extract the libogc2 headers/libraries from the pinned OCI layer and the matching libogc2 source archive into the ignored project directory. They do not install libraries globally or change environment variables. Python with requests and a compatible Windows devkitPPC installation are required. Tested with local GCC 16.1.0 (the upstream container uses 16.2.0). This is a separate local test build, not a byte-for-byte upstream container reproduction.

```powershell
python tools/prepare_windows_sdk.py
python tools/build_windows.py --devkitpro C:/devkitPro
```

Outputs: `build/local-cidr/wiieth-turboftp.dol` and ELF/map/command log. Both scripts accept `--sdk-dir`; build also accepts `--out`. SDK archives and compiled objects stay in ignored build directories.
