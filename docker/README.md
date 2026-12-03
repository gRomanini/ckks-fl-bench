# Build reprodutível via Docker

Para qualquer pessoa verificar os resultados sem instalar OpenFHE no host. Versões fixadas
no `Dockerfile` (`OPENFHE_TAG`) garantem build idêntico.

## x86 (host nativo, mais rápido)
```bash
# da pasta bench/
make docker-bench
# CSV aparece em results/ com BENCH_TARGET=x86-docker
```

## ARM64 emulado (teste de portabilidade)
Implementado em arquivo próprio: **`docker/run_arm64.sh`**. Ele:
1. registra o binfmt do QEMU (`tonistiigi/binfmt --install arm64`);
2. cria/usa um builder do `buildx`;
3. faz o build da imagem para `linux/arm64` (compila o OpenFHE do zero — **lento** sob emulação);
4. executa com `BENCH_TARGET=qemu-arm64`, salvando os CSVs em `results/`.

```bash
make docker-bench-arm64        # atalho
bash docker/run_arm64.sh       # equivalente
```

Pré-requisitos: Docker com `buildx` e permissão para `--privileged` (para registrar o binfmt).

> **Tempo medido em ARM emulado não representa hardware real**: o QEMU não modela clock, cache
> nem banda de memória. Use apenas as métricas portáveis (tamanho de texto cifrado e de chave,
> comunicação).
