#include <cctype>
#include <cstdlib>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "openfhe.h"
#include "ciphertext-ser.h"
#include "cryptocontext-ser.h"
#include "key/key-ser.h"
#include "scheme/ckksrns/ckksrns-ser.h"

#include "bench_harness.hpp"

using namespace lbcrypto;

struct Config {
  uint32_t ring_dim;
  uint32_t mult_depth;
  uint32_t scale_bits;
};

template <typename T>
long serialized_size(const T& obj) {
  std::stringstream ss;
  Serial::Serialize(obj, ss, SerType::BINARY);
  ss.seekg(0, std::ios::end);
  return static_cast<long>(ss.tellg());
}

// CKKS_SCALING selects the OpenFHE scaling technique (FIXEDMANUAL, FIXEDAUTO,
// FLEXIBLEAUTO, FLEXIBLEAUTOEXT). Unset keeps the library default, which in
// OpenFHE v1.1.4 is FLEXIBLEAUTOEXT (one extra RNS limb per ciphertext).
// FIXEDMANUAL gives depth+1 limbs, the same layout as the SEAL baseline.
static const char* scaling_env() {
  const char* s = std::getenv("CKKS_SCALING");
  return (s && *s) ? s : nullptr;
}

int main(int argc, char** argv) {
  const std::string out_path =
      (argc > 1) ? argv[1] : "results/ckks_microbench.csv";
  bench::CsvWriter csv(out_path);

  const char* scaling = scaling_env();
  std::string scheme = "ckks-single";
  if (scaling) {
    scheme += "-";
    for (const char* p = scaling; *p; ++p) scheme += static_cast<char>(std::tolower(*p));
  }

  std::cout << "[ckks_microbench] target=" << bench::target()
            << "  scaling=" << (scaling ? scaling : "default")
            << "  output=" << out_path << "\n";

  std::vector<Config> configs = {
      {8192, 1, 40},
      {16384, 1, 40},
      {32768, 1, 40},
      {65536, 1, 40},
      {16384, 2, 40},
      {32768, 2, 40},
      {65536, 2, 40},
      {16384, 3, 40},
      {32768, 3, 40},
      {65536, 3, 40},
  };
  if (bench::quick()) configs = {{8192, 1, 40}, {16384, 1, 40}};

  std::mt19937 rng(12345);
  std::uniform_real_distribution<double> dist(-1.0, 1.0);

  for (const auto& cfg : configs) {
    const uint32_t slots = cfg.ring_dim / 2;

    CCParams<CryptoContextCKKSRNS> params;
    params.SetMultiplicativeDepth(cfg.mult_depth);
    params.SetScalingModSize(cfg.scale_bits);
    params.SetRingDim(cfg.ring_dim);
    params.SetBatchSize(slots);
    params.SetSecurityLevel(HEStd_128_classic);
    if (scaling) params.SetScalingTechnique(convertToScalingTechnique(std::string(scaling)));

    CryptoContext<DCRTPoly> cc;
    try {
      cc = GenCryptoContext(params);
    } catch (const std::exception& e) {
      std::cout << "  skip ring_dim=" << cfg.ring_dim << " depth="
                << cfg.mult_depth << " (" << e.what() << ")\n";
      continue;
    }
    cc->Enable(PKE);
    cc->Enable(KEYSWITCH);
    cc->Enable(LEVELEDSHE);

    const uint32_t ring_dim = cc->GetRingDimension();
    std::cout << "  config ring_dim=" << ring_dim
              << " depth=" << cfg.mult_depth << " scale=" << cfg.scale_bits
              << " slots=" << slots
              << " scaling=" << params.GetScalingTechnique() << "\n";

    auto emit = [&](const std::string& op, const bench::TimeStats& ts,
                    long bytes = -1) {
      csv.row(scheme, ring_dim, cfg.mult_depth, cfg.scale_bits, slots, op, ts,
              bytes);
    };

    // Public/secret key pair only; the relinearization key is timed separately
    // so the comparison with SEAL measures the same work in each row.
    KeyPair<DCRTPoly> kp;
    emit("KeyGen", bench::measure([&] { kp = cc->KeyGen(); }, 10));
    // OpenFHE caches the evaluation key per secret key, so the cache is cleared
    // before each call; otherwise every repetition after the first is a no-op.
    emit("RelinKeyGen", bench::measure([&] {
           CryptoContextImpl<DCRTPoly>::ClearEvalMultKeys();
           cc->EvalMultKeyGen(kp.secretKey);
         }, 10));

    std::vector<double> vec(slots);
    for (auto& x : vec) x = dist(rng);

    Plaintext pt;
    emit("Encode",
         bench::measure([&] { pt = cc->MakeCKKSPackedPlaintext(vec); }));

    Ciphertext<DCRTPoly> ct;
    emit("Encrypt", bench::measure([&] { ct = cc->Encrypt(kp.publicKey, pt); }));

    Ciphertext<DCRTPoly> ct2 = cc->Encrypt(kp.publicKey, pt);

    // Number of RNS limbs of a fresh ciphertext (stored in artifact_bytes).
    emit("num_limbs", bench::TimeStats{},
         static_cast<long>(ct->GetElements()[0].GetNumOfElements()));

    // EvalAdd and EvalMultScalar are the only homomorphic ops FedAvg needs
    // (weighted sum).
    Ciphertext<DCRTPoly> ct_sum;
    emit("EvalAdd", bench::measure([&] { ct_sum = cc->EvalAdd(ct, ct2); }));

    const double w = 0.5;
    Ciphertext<DCRTPoly> ct_w;
    emit("EvalMultScalar", bench::measure([&] { ct_w = cc->EvalMult(ct, w); }));
    // With FIXEDMANUAL the rescale is explicit; with the AUTO techniques
    // Rescale() is a no-op and the library rescales lazily on later operations.
    emit("EvalMultScalarRescale", bench::measure([&] {
           ct_w = cc->EvalMult(ct, w);
           ct_w = cc->Rescale(ct_w);
         }));

    // Ciphertext-ciphertext multiplication (with relinearization) is not used
    // by FedAvg aggregation; it is measured only for comparability with general
    // HE benchmarks.
    Ciphertext<DCRTPoly> ct_mul;
    emit("EvalMult", bench::measure([&] { ct_mul = cc->EvalMult(ct, ct2); }));

    // OpenFHE's Decrypt also decodes to real numbers; the SEAL baseline times
    // decrypt + decode in its "Decrypt" row for the same reason.
    Plaintext out;
    emit("Decrypt",
         bench::measure([&] { cc->Decrypt(kp.secretKey, ct_sum, &out); }));

    long ct_bytes = serialized_size(ct);
    emit("serialize_ciphertext", bench::measure([&] {
           volatile long b = serialized_size(ct);
           (void)b;
         }, 10), ct_bytes);
    emit("size_pubkey", bench::TimeStats{}, serialized_size(kp.publicKey));
    emit("size_seckey", bench::TimeStats{}, serialized_size(kp.secretKey));
  }

  std::cout << "[ckks_microbench] done.\n";
  return 0;
}
