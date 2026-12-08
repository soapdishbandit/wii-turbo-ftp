# Build the public candidate
Requires Docker and Git. Use the pinned libogc2 container and matching upstream headers. From the repository root:

```sh
git clone https://github.com/extremscorner/libogc2.git ../libogc2
git -C ../libogc2 checkout f7926cef2432e623d18b03828007253d170ecc95
docker run --rm --user "$(id -u):$(id -g)" -v "$PWD:/src" -v "$PWD/../libogc2:/ogc-src:ro" -w /src ghcr.io/extremscorner/libogc2@sha256:e7c2093941b8c78a64d9b958488fc7fb05e081f2ba5abee5ba6f2b6a5dc4efbe sh -c 'make all && make -C examples/turboftp'
```
Output: examples/turboftp/wiieth-turboftp.dol. A build success is not a hardware validation. The owner-tested personal 1.0.0 and this public candidate differ in the removal of a local game-specific read-only disk warmup and version labels.
