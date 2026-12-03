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

template <typename T>
long serialized_size(const T& obj) {
  std::stringstream ss;
  Serial::Serialize(obj, ss, SerType::BINARY);
  ss.seekg(0, std::ios::end);
  return static_cast<long>(ss.tellg());
}

int main(int argc, char** argv) {
  const std::string out_path =
      (argc > 1) ? argv[1] : "results/mkckks_bench.csv";

  std::ofstream csv(out_path);
  csv << "target,scheme,ring_dim,num_devices,operation,mean_ms,median_ms,"
         "min_ms,max_ms,stddev_ms,cpu_user_ms,cpu_sys_ms,repeats,peak_rss_kb,"
         "current_rss_kb,artifact_bytes\n";

  std::cout << "[mkckks_bench] target=" << bench::target()
            << "  output=" << out_path << "\n";

  std::vector<uint32_t> device_counts = {3, 5, 10};
  if (bench::quick()) device_counts = {3};
  const uint32_t ring_dim_req = 16384;

  std::mt19937 rng(2024);
  std::uniform_real_distribution<double> dist(-0.1, 0.1);

  for (uint32_t n_dev : device_counts) {
    CCParams<CryptoContextCKKSRNS> params;
    params.SetMultiplicativeDepth(1);
    params.SetScalingModSize(40);
    params.SetRingDim(ring_dim_req);
    params.SetBatchSize(ring_dim_req / 2);
    params.SetSecurityLevel(HEStd_128_classic);

    CryptoContext<DCRTPoly> cc = GenCryptoContext(params);
    cc->Enable(PKE);
    cc->Enable(KEYSWITCH);
    cc->Enable(LEVELEDSHE);
    cc->Enable(MULTIPARTY);

    const uint32_t ring_dim = cc->GetRingDimension();
    const uint32_t slots = ring_dim / 2;
    std::cout << "  devices=" << n_dev << " ring_dim=" << ring_dim << "\n";

    auto emit = [&](const std::string& op, const bench::TimeStats& ts,
                    long bytes = -1) {
      csv << bench::target() << ",ckks-multikey," << ring_dim << ',' << n_dev
          << ',' << op << ',' << ts.mean_ms << ',' << ts.median_ms << ','
          << ts.min_ms << ',' << ts.max_ms << ',' << ts.stddev_ms << ','
          << ts.cpu_user_ms << ',' << ts.cpu_sys_ms << ',' << ts.repeats << ','
          << bench::peak_rss_kb() << ',' << bench::current_rss_kb() << ',';
      if (bytes < 0)
        csv << '\n';
      else
        csv << bytes << '\n';
      csv.flush();
    };

    // The joint key is built by chaining MultipartyKeyGen across devices; each
    // device only holds its own secret share and no party holds the joint key.
    std::vector<KeyPair<DCRTPoly>> kps;
    emit("joint_keygen", bench::measure([&] {
           kps.clear();
           kps.push_back(cc->KeyGen());
           for (uint32_t i = 1; i < n_dev; ++i)
             kps.push_back(cc->MultipartyKeyGen(kps.back().publicKey));
         }, 5));
    auto joint_pk = kps.back().publicKey;

    std::vector<double> vec(slots);
    for (auto& x : vec) x = dist(rng);
    auto pt = cc->MakeCKKSPackedPlaintext(vec);

    Ciphertext<DCRTPoly> ct;
    emit("encrypt_joint",
         bench::measure([&] { ct = cc->Encrypt(joint_pk, pt); }));

    std::vector<Ciphertext<DCRTPoly>> cts;
    for (uint32_t i = 0; i < n_dev; ++i) cts.push_back(cc->Encrypt(joint_pk, pt));

    Ciphertext<DCRTPoly> ct_agg;
    emit("aggregate", bench::measure([&] {
           ct_agg = cts[0];
           for (uint32_t i = 1; i < n_dev; ++i)
             ct_agg = cc->EvalAdd(ct_agg, cts[i]);
         }));

    emit("partial_decrypt_lead", bench::measure([&] {
           auto p = cc->MultipartyDecryptLead({ct_agg}, kps[0].secretKey);
         }));

    emit("partial_decrypt_main", bench::measure([&] {
           auto p = cc->MultipartyDecryptMain({ct_agg}, kps[1].secretKey);
         }));

    // Full collaborative decryption: lead share, one main share per remaining
    // device, then fusion (the summed work of all devices).
    emit("collaborative_decrypt_total", bench::measure([&] {
           std::vector<Ciphertext<DCRTPoly>> partials(n_dev);
           auto lead = cc->MultipartyDecryptLead({ct_agg}, kps[0].secretKey);
           partials[0] = lead[0];
           for (uint32_t i = 1; i < n_dev; ++i) {
             auto m = cc->MultipartyDecryptMain({ct_agg}, kps[i].secretKey);
             partials[i] = m[0];
           }
           Plaintext result;
           cc->MultipartyDecryptFusion(partials, &result);
         }, 5));

    // Devices compute their partials in parallel in a deployment, so the latency
    // of collaborative decryption is one partial plus the fusion timed here.
    std::vector<Ciphertext<DCRTPoly>> partials(n_dev);
    partials[0] = cc->MultipartyDecryptLead({ct_agg}, kps[0].secretKey)[0];
    for (uint32_t i = 1; i < n_dev; ++i)
      partials[i] = cc->MultipartyDecryptMain({ct_agg}, kps[i].secretKey)[0];
    Plaintext fused;
    emit("fusion", bench::measure([&] {
           cc->MultipartyDecryptFusion(partials, &fused);
         }));

    // Correctness: every device encrypted the same vector, so the aggregate
    // must decrypt to n_dev * vec.
    fused->SetLength(slots);
    const auto got = fused->GetRealPackedValue();
    double max_err = 0.0;
    for (uint32_t i = 0; i < slots; ++i)
      max_err = std::max(max_err, std::fabs(got[i] - n_dev * vec[i]));
    std::cout << "    collaborative decryption max error = " << max_err << "\n";

    // Single-key decryption in the same context, as the overhead baseline.
    auto kp_single = cc->KeyGen();
    auto ct_single = cc->Encrypt(kp_single.publicKey, pt);
    Plaintext out_single;
    emit("decrypt_singlekey_ref", bench::measure([&] {
           cc->Decrypt(kp_single.secretKey, ct_single, &out_single);
         }));

    auto share = cc->MultipartyDecryptMain({ct_agg}, kps[1].secretKey);
    const long share_bytes = serialized_size(share[0]);
    emit("size_partial_share", bench::TimeStats{}, share_bytes);
    emit("comm_collab_decrypt", bench::TimeStats{}, share_bytes * n_dev);
    emit("size_joint_pubkey", bench::TimeStats{}, serialized_size(joint_pk));
  }

  std::cout << "[mkckks_bench] done.\n";
  return 0;
}
