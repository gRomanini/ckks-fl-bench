FROM ubuntu:22.04

ARG OPENFHE_TAG=v1.1.4
ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake git ca-certificates libomp-dev libgmp-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /opt/build

COPY scripts/install_openfhe.sh /opt/build/scripts/install_openfhe.sh
RUN OPENFHE_TAG=${OPENFHE_TAG} bash /opt/build/scripts/install_openfhe.sh /usr/local \
    && rm -rf /tmp/openfhe-development

ARG SEAL_TAG=v4.1.1
COPY scripts/install_seal.sh /opt/build/scripts/install_seal.sh
RUN SEAL_TAG=${SEAL_TAG} bash /opt/build/scripts/install_seal.sh /usr/local \
    && rm -rf /tmp/seal-src

RUN apt-get update && apt-get install -y --no-install-recommends iproute2 \
    && rm -rf /var/lib/apt/lists/*

COPY CMakeLists.txt /opt/bench/CMakeLists.txt
COPY include /opt/bench/include
COPY src /opt/bench/src
COPY scripts /opt/bench/scripts

WORKDIR /opt/bench
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build -j "$(nproc)"

ENV BENCH_TARGET=docker-unknown
ENTRYPOINT ["bash", "scripts/run_bench.sh"]
