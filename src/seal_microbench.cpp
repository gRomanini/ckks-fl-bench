// Microsoft SEAL CKKS microbenchmark, a library-parity baseline for the
// OpenFHE microbenchmark (src/ckks_microbench.cpp). It measures the same CKKS
// primitives, ring dimensions, multiplicative depths and scale (2^40) at
// 128-bit security, so OpenFHE and SEAL can be compared on identical hardware.
// The coefficient modulus {60, 40 x depth, 60} gives depth+1 limbs per
// ciphertext; compare it with OpenFHE run with CKKS_SCALING=FIXEDMANUAL, which
// has the same layout (OpenFHE's default adds one extra limb).

#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "seal/seal.h"

#include "bench_harness.hpp"

using namespace seal;

struct Config {
  uint32_t ring_dim;
  uint32_t mult_depth;
  uint32_t scale_bits;
};

template <typename T>
long serialized_size(const T& obj) {
  std::stringstream ss;
  const std::streamoff n = obj.save(ss, compr_mode_type::none);
  return static_cast<long>(n);
}

int main(int argc, char** argv) {
  const std::string out_path =
      (argc > 1) ? argv[1] : "results/seal_microbench.csv";
  bench::CsvWriter csv(out_path);

  std::cout << "[seal_microbench] target=" << bench::target()
            << "  output=" << out_path << "\n";

  std::vector<Config> configs = {
      {8192, 1, 40},  {16384, 1, 40}, {32768, 1, 40}, {65536, 1, 40},
      {16384, 2, 40}, {32768, 2, 40}, {65536, 2, 40},  {16384, 3, 40},
      {32768, 3, 40}, {65536, 3, 40},
  };
  if (bench::quick()) configs = {{8192, 1, 40}, {16384, 1, 40}};

  std::mt19937 rng(12345);
  std::uniform_real_distribution<double> dist(-1.0, 1.0);

  for (const auto& cfg : configs) {
    const uint32_t slots = cfg.ring_dim / 2;
    const double scale = std::pow(2.0, cfg.scale_bits);

    // Coeff modulus = one 60-bit prime per end plus one scale-sized prime per
    // multiplicative level, mirroring the depth budget of the OpenFHE contexts.
    std::vector<int> bit_sizes;
    bit_sizes.push_back(60);
    for (uint32_t i = 0; i < cfg.mult_depth; ++i) bit_sizes.push_back(cfg.scale_bits);
    bit_sizes.push_back(60);

    EncryptionParameters params(scheme_type::ckks);
    params.set_poly_modulus_degree(cfg.ring_dim);
    try {
      params.set_coeff_modulus(CoeffModulus::Create(cfg.ring_dim, bit_sizes));
    } catch (const std::exception& e) {
      std::cout << "  skip ring_dim=" << cfg.ring_dim << " depth="
                << cfg.mult_depth << " (" << e.what() << ")\n";
      continue;
    }

    SEALContext context(params, true, sec_level_type::tc128);
    if (!context.parameters_set()) {
      std::cout << "  skip ring_dim=" << cfg.ring_dim << " depth="
                << cfg.mult_depth << " (parameters not valid at 128-bit)\n";
      continue;
    }

    std::cout << "  config ring_dim=" << cfg.ring_dim
              << " depth=" << cfg.mult_depth << " scale=" << cfg.scale_bits
              << " slots=" << slots << "\n";

    auto emit = [&](const std::string& op, const bench::TimeStats& ts,
                    long bytes = -1) {
      csv.row("ckks-seal", cfg.ring_dim, cfg.mult_depth, cfg.scale_bits, slots,
              op, ts, bytes);
    };

    CKKSEncoder encoder(context);
    Evaluator evaluator(context);

    PublicKey pk;
    SecretKey sk;
    RelinKeys relin;
    // Public/secret key pair only, as in OpenFHE's KeyGen(); the
    // relinearization key is timed separately (RelinKeyGen).
    emit("KeyGen", bench::measure([&] {
           KeyGenerator keygen(context);
           sk = keygen.secret_key();
           keygen.create_public_key(pk);
         }, 10));
    KeyGenerator keygen(context, sk);
    emit("RelinKeyGen",
         bench::measure([&] { keygen.create_relin_keys(relin); }, 10));

    Encryptor encryptor(context, pk);
    Decryptor decryptor(context, sk);

    std::vector<double> vec(slots);
    for (auto& x : vec) x = dist(rng);

    Plaintext pt;
    emit("Encode", bench::measure([&] { encoder.encode(vec, scale, pt); }));

    Ciphertext ct;
    emit("Encrypt", bench::measure([&] { encryptor.encrypt(pt, ct); }));

    Ciphertext ct2;
    encryptor.encrypt(pt, ct2);

    // Number of RNS limbs of a fresh ciphertext (stored in artifact_bytes).
    emit("num_limbs", bench::TimeStats{}, static_cast<long>(ct.coeff_modulus_size()));

    // EvalAdd and EvalMultScalar (multiply by an encoded scalar) are the only
    // homomorphic operations FedAvg aggregation needs.
    Ciphertext ct_sum;
    emit("EvalAdd", bench::measure([&] { evaluator.add(ct, ct2, ct_sum); }));

    // OpenFHE's EvalMult(ct, double) takes the raw scalar, so the scalar
    // encoding is timed here too. The Rescale row adds the explicit rescale
    // that SEAL needs before the product can be combined with fresh ciphertexts.
    Plaintext pt_w;
    Ciphertext ct_w;
    emit("EvalMultScalar", bench::measure([&] {
           encoder.encode(0.5, ct.parms_id(), scale, pt_w);
           evaluator.multiply_plain(ct, pt_w, ct_w);
         }));
    emit("EvalMultScalarRescale", bench::measure([&] {
           encoder.encode(0.5, ct.parms_id(), scale, pt_w);
           evaluator.multiply_plain(ct, pt_w, ct_w);
           evaluator.rescale_to_next_inplace(ct_w);
         }));

    // Ciphertext-ciphertext multiplication (with relinearization) is not used
    // by FedAvg; measured only for comparability with general HE benchmarks.
    Ciphertext ct_mul;
    emit("EvalMult", bench::measure([&] {
           evaluator.multiply(ct, ct2, ct_mul);
           evaluator.relinearize_inplace(ct_mul, relin);
         }));

    // "Decrypt" includes decoding to real numbers, matching OpenFHE's Decrypt;
    // "DecryptOnly" is the bare decryption, kept for reference.
    Plaintext out;
    std::vector<double> decoded;
    emit("Decrypt", bench::measure([&] {
           decryptor.decrypt(ct_sum, out);
           encoder.decode(out, decoded);
         }));
    emit("DecryptOnly",
         bench::measure([&] { decryptor.decrypt(ct_sum, out); }));

    long ct_bytes = serialized_size(ct);
    emit("serialize_ciphertext", bench::measure([&] {
           volatile long b = serialized_size(ct);
           (void)b;
         }, 10), ct_bytes);
    emit("size_pubkey", bench::TimeStats{}, serialized_size(pk));
    emit("size_seckey", bench::TimeStats{}, serialized_size(sk));
  }

  std::cout << "[seal_microbench] done.\n";
  return 0;
}
