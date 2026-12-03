#include <algorithm>
#include <cmath>
#include <fstream>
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
  uint32_t model_dim;
  uint32_t num_clients;
};

template <typename T>
long serialized_size(const T& obj) {
  std::stringstream ss;
  Serial::Serialize(obj, ss, SerType::BINARY);
  ss.seekg(0, std::ios::end);
  return static_cast<long>(ss.tellg());
}

static std::vector<Ciphertext<DCRTPoly>> encrypt_model(
    const CryptoContext<DCRTPoly>& cc, const PublicKey<DCRTPoly>& pk,
    const std::vector<double>& model, uint32_t slots) {
  std::vector<Ciphertext<DCRTPoly>> cts;
  for (size_t off = 0; off < model.size(); off += slots) {
    const size_t end = std::min<size_t>(off + slots, model.size());
    std::vector<double> chunk(model.begin() + off, model.begin() + end);
    cts.push_back(cc->Encrypt(pk, cc->MakeCKKSPackedPlaintext(chunk)));
  }
  return cts;
}

// Usage: ckks_model_bench <csv> [model_dim num_clients]
//        ckks_model_bench --list-configs
// With a configuration, only it runs and its rows are appended to <csv>, so a
// caller can give each configuration a fresh process (memory is per process).
int main(int argc, char** argv) {
  std::vector<Config> configs = {
      {16384, 1000, 5},
      {16384, 5000, 5},
      {16384, 7850, 5},  // logistic regression on MNIST (784*10 + 10)
      {16384, 20000, 5},
      {16384, 50000, 5},
      {16384, 100000, 5},
      {16384, 250000, 5},
      {16384, 500000, 5},
      {16384, 1000000, 5},
      {16384, 100000, 3},
      {16384, 100000, 10},
  };
  if (bench::quick()) configs = {{16384, 1000, 5}, {16384, 7850, 5}, {16384, 20000, 3}};

  if (argc > 1 && std::string(argv[1]) == "--list-configs") {
    for (const auto& c : configs) std::cout << c.model_dim << ' ' << c.num_clients << '\n';
    return 0;
  }
  const std::string out_path =
      (argc > 1) ? argv[1] : "results/ckks_model_bench.csv";

  const bool single = argc > 3;
  if (single) {
    configs = {{16384, static_cast<uint32_t>(std::stoul(argv[2])),
                static_cast<uint32_t>(std::stoul(argv[3]))}};
  }

  bool write_header = true;
  if (single) {
    std::ifstream probe(out_path);
    write_header = !probe.good() || probe.peek() == std::ifstream::traits_type::eof();
  }
  std::ofstream csv(out_path, single ? std::ios::app : std::ios::trunc);
  if (write_header) {
    csv << "target,scheme,ring_dim,model_dim,num_clients,num_ciphertexts,phase,"
           "mean_ms,median_ms,min_ms,max_ms,stddev_ms,cpu_user_ms,cpu_sys_ms,"
           "repeats,peak_rss_kb,current_rss_kb,bytes_per_client,bytes_total_round,"
           "max_abs_err,mean_abs_err\n";
  }

  std::cout << "[ckks_model_bench] target=" << bench::target()
            << "  output=" << out_path << "\n";

  std::mt19937 rng(987);
  std::uniform_real_distribution<double> dist(-0.1, 0.1);

  // Repetitions for the round phases; the largest models take ~1 s per phase.
  const int kReps = 10, kWarmup = 2;

  for (const auto& cfg : configs) {
    CCParams<CryptoContextCKKSRNS> params;
    params.SetMultiplicativeDepth(1);
    params.SetScalingModSize(40);
    params.SetRingDim(cfg.ring_dim);
    params.SetBatchSize(cfg.ring_dim / 2);
    params.SetSecurityLevel(HEStd_128_classic);

    CryptoContext<DCRTPoly> cc = GenCryptoContext(params);
    cc->Enable(PKE);
    cc->Enable(KEYSWITCH);
    cc->Enable(LEVELEDSHE);

    const uint32_t ring_dim = cc->GetRingDimension();
    const uint32_t slots = ring_dim / 2;
    const uint32_t num_ct =
        static_cast<uint32_t>(std::ceil(double(cfg.model_dim) / slots));

    std::cout << "  model_dim=" << cfg.model_dim
              << " clients=" << cfg.num_clients << " ring_dim=" << ring_dim
              << " ciphertexts=" << num_ct << "\n";

    auto emit = [&](const std::string& phase, const bench::TimeStats& ts,
                    long bytes_client, long bytes_round, double max_err = -1,
                    double mean_err = -1) {
      csv << bench::target() << ",ckks-single," << ring_dim << ','
          << cfg.model_dim << ',' << cfg.num_clients << ',' << num_ct << ','
          << phase << ',' << ts.mean_ms << ',' << ts.median_ms << ','
          << ts.min_ms << ',' << ts.max_ms << ',' << ts.stddev_ms << ','
          << ts.cpu_user_ms << ',' << ts.cpu_sys_ms << ',' << ts.repeats << ','
          << bench::peak_rss_kb() << ',' << bench::current_rss_kb() << ','
          << bytes_client << ',' << bytes_round << ',';
      if (max_err < 0)
        csv << ",\n";
      else
        csv << max_err << ',' << mean_err << '\n';
      csv.flush();
    };

    auto kp = cc->KeyGen();

    std::vector<std::vector<double>> models(cfg.num_clients,
                                            std::vector<double>(cfg.model_dim));
    for (auto& m : models)
      for (auto& x : m) x = dist(rng);

    // FedAvg weights w_c = n_c / sum(n), with non-uniform local dataset sizes.
    std::vector<double> weights(cfg.num_clients);
    double n_total = 0.0;
    for (uint32_t c = 0; c < cfg.num_clients; ++c) n_total += 100.0 * (c + 1);
    for (uint32_t c = 0; c < cfg.num_clients; ++c)
      weights[c] = 100.0 * (c + 1) / n_total;

    std::vector<double> ref(cfg.model_dim, 0.0);
    for (uint32_t c = 0; c < cfg.num_clients; ++c)
      for (uint32_t i = 0; i < cfg.model_dim; ++i)
        ref[i] += weights[c] * models[c][i];

    std::vector<Ciphertext<DCRTPoly>> client0 =
        encrypt_model(cc, kp.publicKey, models[0], slots);
    long bytes_client = 0;
    for (const auto& c : client0) bytes_client += serialized_size(c);
    const long bytes_round = bytes_client * cfg.num_clients;

    // One client's encryption: clients encrypt in parallel in a real round.
    std::vector<Ciphertext<DCRTPoly>> tmp;
    emit("encrypt_model",
         bench::measure(
             [&] { tmp = encrypt_model(cc, kp.publicKey, models[0], slots); },
             kReps, kWarmup),
         bytes_client, bytes_round);
    tmp.clear();

    std::vector<std::vector<Ciphertext<DCRTPoly>>> enc(cfg.num_clients);
    enc[0] = client0;
    for (uint32_t c = 1; c < cfg.num_clients; ++c)
      enc[c] = encrypt_model(cc, kp.publicKey, models[c], slots);

    // From here on the process holds what the aggregator holds (keys and every
    // client's ciphertexts), so current_rss_kb on the aggregation rows
    // approximates the aggregator's memory. Plaintext models are released.
    models.clear();
    models.shrink_to_fit();

    // Weighted FedAvg aggregation: sum_c w_c * ct_c (scalar mult + addition).
    std::vector<Ciphertext<DCRTPoly>> agg;
    emit("aggregate_round", bench::measure([&] {
           agg.assign(num_ct, nullptr);
           for (uint32_t j = 0; j < num_ct; ++j) {
             agg[j] = cc->EvalMult(enc[0][j], weights[0]);
             for (uint32_t c = 1; c < cfg.num_clients; ++c)
               agg[j] = cc->EvalAdd(agg[j], cc->EvalMult(enc[c][j], weights[c]));
           }
         }, kReps, kWarmup), bytes_client, bytes_round);

    // Sum only: clients scale their updates before encrypting.
    std::vector<Ciphertext<DCRTPoly>> agg_sum;
    emit("aggregate_round_unweighted", bench::measure([&] {
           agg_sum = enc[0];
           for (uint32_t c = 1; c < cfg.num_clients; ++c)
             for (uint32_t j = 0; j < num_ct; ++j)
               agg_sum[j] = cc->EvalAdd(agg_sum[j], enc[c][j]);
         }, kReps, kWarmup), bytes_client, bytes_round);
    agg_sum.clear();

    emit("decrypt_round", bench::measure([&] {
           Plaintext pt;
           for (uint32_t j = 0; j < num_ct; ++j)
             cc->Decrypt(kp.secretKey, agg[j], &pt);
         }, kReps, kWarmup), bytes_client, bytes_round);

    std::vector<double> dec;
    dec.reserve(static_cast<size_t>(num_ct) * slots);
    for (uint32_t j = 0; j < num_ct; ++j) {
      Plaintext pt;
      cc->Decrypt(kp.secretKey, agg[j], &pt);
      pt->SetLength(slots);
      auto v = pt->GetRealPackedValue();
      dec.insert(dec.end(), v.begin(), v.end());
    }
    double max_err = 0.0, sum_err = 0.0;
    for (uint32_t i = 0; i < cfg.model_dim; ++i) {
      double e = std::fabs(dec[i] - ref[i]);
      max_err = std::max(max_err, e);
      sum_err += e;
    }
    emit("approx_error", bench::TimeStats{}, bytes_client, bytes_round, max_err,
         sum_err / cfg.model_dim);

    // Plaintext reference for the same weighted sum. The models were released
    // above, so it runs on decrypted vectors of the same size.
    const long pt_bytes_client = static_cast<long>(cfg.model_dim) * 8;
    std::vector<std::vector<double>> plain(cfg.num_clients,
                                           std::vector<double>(dec.begin(), dec.begin() + cfg.model_dim));
    std::vector<double> psum(cfg.model_dim);
    emit("plaintext_aggregate", bench::measure([&] {
           for (uint32_t i = 0; i < cfg.model_dim; ++i) {
             double s = 0.0;
             for (uint32_t c = 0; c < cfg.num_clients; ++c)
               s += weights[c] * plain[c][i];
             psum[i] = s;
           }
         }, kReps, kWarmup), pt_bytes_client, pt_bytes_client * cfg.num_clients);
  }

  std::cout << "[ckks_model_bench] done.\n";
  return 0;
}
