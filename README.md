# Benchmark CKKS — TCC

Mede o custo do **CKKS** (OpenFHE v1.1.4) na agregação segura de aprendizado federado, com
duas linhas de base: **Paillier** (GMP) e **SEAL** 4.1.1, e a rodada de ponta a ponta entre
contêineres sob rede emulada. Tudo roda em x86 com Docker.

Fundamentação em `../docs/01-...md`, decisões em `../docs/02-...md` e a revisão de outubro
(o porquê de cada correção abaixo) em `../docs/08-revisao-outubro-2026.md`.

## O que cada binário mede

| Binário | O que mede | CSV |
|---|---|---|
| `ckks_microbench` | Primitivas por N e profundidade: `KeyGen` (par de chaves), `RelinKeyGen`, `Encode`, `Encrypt`, `EvalAdd`, `EvalMultScalar`, `EvalMultScalarRescale`, `EvalMult`, `Decrypt` (inclui decodificação), tamanhos e `num_limbs` (componentes RNS, na coluna `artifact_bytes`) | `_micro_` (técnica de escala padrão, `FLEXIBLEAUTOEXT`) e `_microfixed_` (`CKKS_SCALING=FIXEDMANUAL`) |
| `ckks_model_bench` | Rodada de FL por dimensão do modelo e nº de clientes: cifragem de um cliente, agregação **ponderada** (Σ wᵢ·cᵢ), agregação sem peso, decifragem, erro e referência em claro | `_model_` |
| `mkckks_bench` | Chave coletiva (threshold): geração encadeada, cifragem, agregação, parcial por dispositivo, **fusão**, decifragem total, decifragem de chave única de referência e tamanhos | `_mk_` |
| `seal_microbench` | Mesmas primitivas na SEAL, com cadeia `{60, 40×L, 60}` | `_seal_` |
| `paillier_model_bench` | Paillier 3072 bits: primitivas (cifragem, cifragem com rⁿ pré-computado, soma, multiplicação por escalar, decifragem simples e por CRT) e a mesma rodada ponderada | `_paillier_` |

Cada execução de `scripts/run_bench.sh` também grava:

- `_env_<ts>.txt`: hardware, sistema, compilador e versões das bibliotecas (para a metodologia);
- `_sysmon_<ts>.csv`: uso de CPU, frequência e temperatura a cada segundo;
- `_phases_<ts>.csv`: início e fim de cada benchmark, para cruzar com o sysmon.

## Rodada de ponta a ponta com rede emulada

`fl_net_round` executa a rodada com um processo por parte: um contêiner agregador e um por
cliente, ligados por TCP. Os clientes cifram e enviam, o agregador soma e devolve o agregado,
e a decifragem é feita por cada cliente (`single`) ou de forma colaborativa, com fusão no
agregador (`threshold`). `scripts/netem.sh` limita a taxa e acrescenta atraso com `tc`
(netem no enlace de subida de cada cliente; HTB + netem por cliente no agregador, para que os
clientes não disputem um mesmo gargalo).

```bash
make docker-net-quick   # teste rápido (~1 min)
make docker-net         # rodada completa (~25 min), CSV em results/*_net_*.csv
make plots              # inclui net_round_time.png e a tabela no summary.md
```

Perfis (taxa simétrica, atraso por sentido): `none` (sem limitação), `r100` (100 Mbit/s, 1 ms),
`r20` (20 Mbit/s, 10 ms), `r5` (5 Mbit/s, 25 ms) e `r1` (1 Mbit/s, 50 ms). Configurações cujo
envio passaria de `MAX_UPLOAD_S` (60 s) são puladas. A primeira rodada de cada configuração é
de aquecimento e não é gravada; `NET_ROUNDS` (padrão 5) define quantas são gravadas. Cada
cliente usa `CLIENT_THREADS` threads (padrão 1), porque todos dividem a mesma máquina.

## Como ler as métricas (e por que mudaram em outubro)

- **OpenFHE × SEAL**: compare a SEAL com o `_microfixed_`, que tem o mesmo número de
  componentes RNS (`num_limbs` = profundidade + 1). A técnica padrão da OpenFHE acrescenta um
  componente, o que deixa o texto cifrado 50% maior. Nas duas bibliotecas, `Decrypt` inclui a
  decodificação e `KeyGen` exclui a chave de relinearização (medida em `RelinKeyGen`).
- **Multiplicação por escalar**: na técnica padrão, `EvalMult(ct, double)` já inclui o
  *rescale* automático; em `FIXEDMANUAL`, o *rescale* está só em `EvalMultScalarRescale`.
- **Agregação**: `aggregate_round` é a ponderada do FedAvg. `aggregate_round_unweighted`
  corresponde ao caso em que cada cliente multiplica a própria atualização pelo seu peso
  (ou por nᵢ) antes de cifrar, e o servidor divide por Σnᵢ depois de decifrar: o agregador
  só soma.
- **Memória do agregador**: use `current_rss_kb` na linha `aggregate_round`. Nesse ponto, o
  processo guarda as chaves e os textos cifrados de todos os clientes, e os modelos em claro
  já foram liberados. `peak_rss_kb` é o pico do processo inteiro, incluindo a fase de
  cifragem. Cada configuração roda em um processo próprio.
- **Decifragem colaborativa**: `collaborative_decrypt_total` soma o trabalho de todos os
  dispositivos numa máquina só. A **latência** com parciais em paralelo é
  `partial_decrypt_main + fusion`; o `summary.md` já calcula esse valor.
- **Paillier**: as rodadas usam decifragem por CRT e ponto fixo de 40 bits (o mesmo 2^40 do
  CKKS). Não há empacotamento de valores, então o Paillier continua sendo um limite superior
  de custo.

## Rodar no x86

Só precisa de **Docker**. As versões fixadas no `Dockerfile` garantem um build idêntico.

```bash
make docker-quick     # teste rápido (~1 min): confere se tudo compila e roda
make docker-bench     # rodada completa (Paillier incluído: ~15 min)
make plots            # gráficos e results/plots/summary.md
```

Para números que vão para o texto, rode com a máquina **ociosa** (feche navegador, IDE e
outras sessões) e, num notebook, ligado na tomada. Variáveis úteis:
`OMP_NUM_THREADS=4` fixa as threads (e entra no rótulo), `SKIP_PAILLIER=1` pula o Paillier.

## Caminho nativo (sem Docker)

Pré-requisitos: CMake ≥ 3.5, g++ (C++17), `libgmp-dev` e, para a SEAL, git.

```bash
sudo bash scripts/install_openfhe.sh /usr/local
sudo bash scripts/install_seal.sh /usr/local
bash scripts/build.sh
BENCH_TARGET=x86-native bash scripts/run_bench.sh
```

## Plano B — ARM64 emulado

`make docker-bench-arm64` roda o mesmo benchmark sob QEMU. **Os tempos sob emulação não
representam hardware ARM real**; só tamanhos e comunicação valem. Detalhes em `docker/README.md`.

## Estrutura

```
bench/
├── CMakeLists.txt
├── include/bench_harness.hpp     # cronômetro, memória, CSV, BENCH_QUICK
├── src/                          # os cinco benchmarks e fl_net_round
├── scripts/
│   ├── run_bench.sh              # roda tudo e grava CSVs + env + sysmon + fases
│   ├── sysmon.sh                 # CPU, frequência e temperatura a 1 Hz
│   ├── collect_env.sh            # hardware e versões
│   ├── run_net.sh / netem.sh     # rodada de ponta a ponta e emulação de rede
│   ├── install_openfhe.sh / install_seal.sh / build.sh
├── analysis/
│   └── plot_results.py           # gráficos e summary.md
├── docker/
└── results/
```
