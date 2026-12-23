FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive \
    CMAKE_BUILD_PARALLEL_LEVEL=4 \
    MAKEFLAGS=-j4

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential \
        ca-certificates \
        clang \
        clang-format \
        cmake \
        creduce \
        gcovr \
        libclang-rt-dev \
        llvm \
        ninja-build \
        python3 \
        valgrind \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /work
CMD ["bash"]
