IMAGE ?= ckks-microbench
PLATFORM_ARM ?= linux/arm64

.PHONY: help docker-build docker-net docker-net-variants docker-net-extra docker-error-check docker-net-quick docker-bench docker-quick docker-bench-arm64 native-install native-build native-run native-quick plots clean

# Passed through to the container when set on the host.
DOCKER_ENV = -e OMP_NUM_THREADS -e BENCH_QUICK -e SKIP_PAILLIER -e IDLE_SECONDS

help:
	@echo "docker-bench        build image and run benchmark (x86 host)"
	@echo "docker-quick        build image and run a quick smoke test (no Paillier)"
	@echo "docker-net          end-to-end rounds between containers under emulated networks"
	@echo "docker-net-variants depth-0 and plaintext rounds, single-thread microbenchmarks"
	@echo "docker-net-extra    rounds with packet loss and with CPU-limited clients"
	@echo "docker-error-check  decryption error by scaling technique, depth and scaling factor"
	@echo "docker-net-quick    smoke test of docker-net"
	@echo "docker-bench-arm64  build and run under emulated ARM64 (needs qemu/binfmt)"
	@echo "native-install      build+install OpenFHE on the host"
	@echo "native-build        build the benchmark on the host"
	@echo "native-run          run the benchmark on the host"
	@echo "native-quick        quick smoke test on the host (no Paillier)"
	@echo "plots               regenerate plots and summary from results/"
	@echo "clean               remove build/ and the docker image"

docker-bench:
	docker build -f docker/Dockerfile -t $(IMAGE) .
	mkdir -p results
	docker run --rm -e BENCH_TARGET=x86-docker $(DOCKER_ENV) -v $(PWD)/results:/opt/bench/results $(IMAGE)

docker-build:
	docker build -f docker/Dockerfile -t $(IMAGE) .

docker-net: docker-build
	bash scripts/run_net.sh

docker-net-quick: docker-build
	BENCH_QUICK=1 bash scripts/run_net.sh

docker-quick:
	docker build -f docker/Dockerfile -t $(IMAGE) .
	mkdir -p results
	docker run --rm -e BENCH_TARGET=x86-docker -e BENCH_QUICK=1 -e SKIP_PAILLIER=1 -v $(PWD)/results:/opt/bench/results $(IMAGE)

docker-bench-arm64:
	bash docker/run_arm64.sh

native-install:
	bash scripts/install_openfhe.sh

native-build:
	bash scripts/build.sh

native-run:
	bash scripts/run_bench.sh

native-quick:
	BENCH_QUICK=1 SKIP_PAILLIER=1 bash scripts/run_bench.sh

plots:
	python3 analysis/plot_results.py results
	python3 analysis/make_diagrams.py results/plots

clean:
	rm -rf build
	-docker rmi $(IMAGE) $(IMAGE)-arm64 2>/dev/null || true

docker-net-variants: docker-build
	bash scripts/run_net_variants.sh

docker-error-check: docker-build
	bash scripts/run_error_check.sh

docker-net-extra: docker-build
	bash scripts/run_net_extra.sh
