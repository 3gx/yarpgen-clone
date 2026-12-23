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
# C++ front end of the same GCC snapshot. Pinned to the installed gcc-17, so
# this layer can never swap the compiler under test for a newer one.
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      "g++-17=$(dpkg-query -W -f='${Version}' gcc-17)" \
 && rm -rf /var/lib/apt/lists/* \
 && dpkg-query -W -f='${Package} ${Version}\n' > /etc/yarpgen-image-packages.txt
# Debug symbols of both compilers, for the coverage approximation
# (harness/coverage.py). Pinned to the installed versions. apt.llvm.org keeps
# only the latest nightly, so this layer fails once the nightly has moved on:
# rebuild the whole image then.
RUN echo "deb http://deb.debian.org/debian-debug unstable-debug main" \
      > /etc/apt/sources.list.d/debian-debug.list \
 && apt-get update \
 && CC1PKG="$(dpkg -S "$(gcc-17 -print-prog-name=cc1)" | cut -d: -f1)" \
 && apt-get install -y --no-install-recommends \
      "${CC1PKG}-dbgsym=$(dpkg-query -W -f='${Version}' "${CC1PKG}")" \
      "libllvm24-dbgsym=$(dpkg-query -W -f='${Version}' libllvm24)" \
 && rm -rf /var/lib/apt/lists/* \
 && dpkg-query -W -f='${Package} ${Version}\n' > /etc/yarpgen-image-packages.txt
WORKDIR /work
