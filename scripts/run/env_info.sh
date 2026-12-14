#!/bin/bash
# Print hardware, compiler and build options for the current run (redirect to env.txt).
ROOT_DIR="${ROOT_DIR:-$(cd "$(dirname "$0")/../.." && pwd)}"
echo "date: $(date -u +%FT%TZ)"
echo "git: $(git -C "$ROOT_DIR" rev-parse --short HEAD) $(git -C "$ROOT_DIR" status --porcelain | wc -l | tr -d ' ') dirty files"
echo "os: $(uname -srm)"
if [ "$(uname)" = Darwin ]; then
  echo "cpu: $(sysctl -n machdep.cpu.brand_string) ($(sysctl -n hw.ncpu) cores)"
  echo "mem_bytes: $(sysctl -n hw.memsize)"
else
  echo "cpu: $(lscpu | sed -n 's/^Model name: *//p') ($(nproc) cores)"
  echo "mem_kb: $(awk '/MemTotal/{print $2}' /proc/meminfo)"
fi
echo "compiler: $(${CXX:-c++} --version | head -1)"
grep -E "^(CMAKE_BUILD_TYPE|USE_RTTI|CMAKE_CXX_FLAGS)(:| =)" "$ROOT_DIR/build/CMakeCache.txt" 2>/dev/null
echo "storage: $(df -h "$PWD" | tail -1)"
