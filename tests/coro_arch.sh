#!/bin/sh
# Coroutine switch on every CPU/ABI we can run (v0.14).  Usage: sh tests/coro_arch.sh   (from the repository root)
# Each run forces coroutines (-DMWE_REQUIRE_COROUTINES: the build fails instead of silently using the v0.12 fallback) and runs the JS suites,
# the async/modern/coro ones only pass with real coroutines.
#   native            x86-64 System V (or whatever this machine is)
#   win64-on-linux    the Windows switch (ms_abi, xmm6-15, rdi/rsi) running on Linux: everything but the TEB fields
#   aarch64           AArch64 AAPCS64 under qemu-user (needs gcc-aarch64-linux-gnu + qemu-user; skipped if missing)
# The real Windows switch (TEB fields included) cannot run in this sandbox; the Windows job of .github/workflows/Build.yml exercises it.
fail=0
run() { name=$1; shift; if env "$@" sh tests/js/run.sh >/tmp/coro_arch.$$ 2>&1; then echo "ok   $name"; else echo "FAIL $name"; tail -5 /tmp/coro_arch.$$; fail=1; fi; }
case $(uname -m) in
  x86_64) run native CC="cc -DMWE_REQUIRE_COROUTINES"; run win64-on-linux CC="cc -DMWE_JCO_WIN64_ON_LINUX -DMWE_REQUIRE_COROUTINES"
          run "native, GC stress" CC="cc -O1 -DJGC_STRESS=3000 -DMWE_REQUIRE_COROUTINES";;
  aarch64|arm64) run native CC="cc -DMWE_REQUIRE_COROUTINES"; run "native, GC stress" CC="cc -O1 -DJGC_STRESS=3000 -DMWE_REQUIRE_COROUTINES";;
esac
if command -v aarch64-linux-gnu-gcc >/dev/null 2>&1 && command -v qemu-aarch64 >/dev/null 2>&1 && [ "$(uname -m)" != aarch64 ]; then
  run aarch64 RUN=qemu-aarch64 CC="aarch64-linux-gnu-gcc -static -DMWE_REQUIRE_COROUTINES"
  run "aarch64, GC stress" RUN=qemu-aarch64 CC="aarch64-linux-gnu-gcc -static -O1 -DJGC_STRESS=3000 -DMWE_REQUIRE_COROUTINES"
else echo "skip aarch64 (needs gcc-aarch64-linux-gnu and qemu-user)"; fi
rm -f /tmp/coro_arch.$$
[ $fail = 0 ] && echo "coroutine checks passed"; exit $fail
