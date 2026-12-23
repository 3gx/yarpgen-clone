# Controlled environment for all YARPGen experiments (AGENTS.md, rule 6).
# Packaged compilers only: GCC trunk snapshot from Debian unstable and the
# LLVM nightly from apt.llvm.org. Nothing but this project is built from source.
FROM debian:unstable-slim
ENV DEBIAN_FRONTEND=noninteractive
RUN mkdir -p /etc/apt/keyrings \
 && apt-get update \
 && apt-get install -y --no-install-recommends ca-certificates curl \
 && curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key \
      -o /etc/apt/keyrings/apt.llvm.org.asc \
 && echo "deb [signed-by=/etc/apt/keyrings/apt.llvm.org.asc] https://apt.llvm.org/unstable/ llvm-toolchain main" \
      > /etc/apt/sources.list.d/llvm.list \
 && apt-get update \
 && apt-get install -y --no-install-recommends \
      gcc-17 clang-24 libclang-rt-24-dev \
      g++ cmake ninja-build make python3 libc6-dev \
 && rm -rf /var/lib/apt/lists/* \
 && dpkg-query -W -f='${Package} ${Version}\n' > /etc/yarpgen-image-packages.txt
# Test-case reducer and dynamic analysis, also from packages.
RUN apt-get update \
 && apt-get install -y --no-install-recommends cvise valgrind \
 && rm -rf /var/lib/apt/lists/* \
 && dpkg-query -W -f='${Package} ${Version}\n' > /etc/yarpgen-image-packages.txt
WORKDIR /work
