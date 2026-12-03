// Cost of deserializing a message of ciphertexts, split into its parts: the
// whole message, the crypto context alone (OpenFHE embeds it once per archive)
// and the copy of the receive buffer into a stream.
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "openfhe.h"
#include "ciphertext-ser.h"
#include "cryptocontext-ser.h"
#include "key/key-ser.h"
#include "scheme/ckksrns/ckksrns-ser.h"

using namespace lbcrypto;
using Clock = std::chrono::steady_clock;

namespace {

template <typename F>
std::vector<double> timed(F&& fn, int repeats = 20) {
  std::vector<double> t;
  for (int r = 0; r < repeats + 2; ++r) {
    const auto t0 = Clock::now();
    fn();
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    if (r >= 2) t.push_back(ms);
  }
  std::sort(t.begin(), t.end());
  return t;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string out_path = (argc > 1) ? argv[1] : "results/ckks_deserialize_check.csv";
  const uint32_t ring_dim = 16384, slots = ring_dim / 2;

  CCParams<CryptoContextCKKSRNS> params;
  params.SetMultiplicativeDepth(1);
  params.SetScalingModSize(40);
  params.SetRingDim(ring_dim);
  params.SetBatchSize(slots);
  params.SetSecurityLevel(HEStd_128_classic);
  CryptoContext<DCRTPoly> cc = GenCryptoContext(params);
  cc->Enable(PKE);
  cc->Enable(KEYSWITCH);
  cc->Enable(LEVELEDSHE);
  const auto keys = cc->KeyGen();
  const std::vector<double> values(slots, 0.05);

  std::ofstream csv(out_path);
  csv << "item,num_ciphertexts,bytes,median_ms,min_ms,max_ms\n";
  auto emit = [&](const std::string& item, int n, size_t bytes, const std::vector<double>& t) {
    csv << item << ',' << n << ',' << bytes << ',' << t[t.size() / 2] << ',' << t.front() << ','
        << t.back() << '\n';
    std::cout << "  " << item << " n=" << n << " median=" << t[t.size() / 2] << " ms\n";
  };

  for (int n : {1, 13}) {
    std::vector<Ciphertext<DCRTPoly>> message;
    for (int i = 0; i < n; ++i)
      message.push_back(cc->Encrypt(keys.publicKey, cc->MakeCKKSPackedPlaintext(values)));
    std::ostringstream os;
    Serial::Serialize(message, os, SerType::BINARY);
    const std::string bytes = os.str();

    emit("message", n, bytes.size(), timed([&] {
           std::vector<Ciphertext<DCRTPoly>> out;
           std::istringstream is(std::string(bytes.data(), bytes.size()));
           Serial::Deserialize(out, is, SerType::BINARY);
         }));
    emit("buffer_copy", n, bytes.size(), timed([&] {
           std::istringstream is(std::string(bytes.data(), bytes.size()));
           (void)is;
         }));
  }

  std::ostringstream os;
  Serial::Serialize(cc, os, SerType::BINARY);
  const std::string context_bytes = os.str();
  emit("context", 0, context_bytes.size(), timed([&] {
         CryptoContext<DCRTPoly> restored;
         std::istringstream is(context_bytes);
         Serial::Deserialize(restored, is, SerType::BINARY);
       }));

  std::cout << "[ckks_deserialize_check] wrote " << out_path << "\n";
  return 0;
}
