// Decryption error of the aggregate as a function of the scaling technique,
// the multiplicative depth and the scaling factor, in the single-key and the
// collective-key modes. Also records the scaling factor the library reports for
// the aggregate, decrypts the same ciphertext twice, to expose the randomness
// added during decryption and decoding, and probes how large a sum of constant
// vectors can get before the plaintext overflows the modulus. The modulus size
// is recorded so that the headroom above the scaling factor can be derived.
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "openfhe.h"

using namespace lbcrypto;

namespace {

std::vector<double> decode(const Plaintext& p, uint32_t n) {
  p->SetLength(n);
  return p->GetRealPackedValue();
}

double max_diff(const std::vector<double>& a, const std::vector<double>& b) {
  double e = 0.0;
  for (size_t i = 0; i < a.size(); ++i) e = std::max(e, std::fabs(a[i] - b[i]));
  return e;
}

struct Config {
  const char* technique;
  ScalingTechnique tech;
  uint32_t depth;
  uint32_t scale_bits;
};

}  // namespace

int main(int argc, char** argv) {
  const std::string out_path = (argc > 1) ? argv[1] : "results/ckks_error_check.csv";
  const uint32_t ring_dim = 16384, slots = ring_dim / 2;
  const std::vector<Config> configs = {
      {"FLEXIBLEAUTOEXT", FLEXIBLEAUTOEXT, 1, 40}, {"FLEXIBLEAUTOEXT", FLEXIBLEAUTOEXT, 0, 40},
      {"FLEXIBLEAUTOEXT", FLEXIBLEAUTOEXT, 1, 50},
      {"FIXEDMANUAL", FIXEDMANUAL, 1, 40},         {"FIXEDMANUAL", FIXEDMANUAL, 0, 40},
      {"FIXEDMANUAL", FIXEDMANUAL, 1, 50},         {"FIXEDMANUAL", FIXEDMANUAL, 0, 50},
      {"FIXEDMANUAL", FIXEDMANUAL, 1, 59}};

  std::ofstream csv(out_path);
  csv << "technique,mult_depth,scale_bits,num_clients,mode,aggregation,num_limbs,"
         "log2_scale,max_abs_err,redecrypt_max_diff,max_exact_sum,log2_modulus\n";
  std::mt19937 rng(2024);
  std::uniform_real_distribution<double> dist(-0.1, 0.1);

  for (const auto& c : configs) {
    for (uint32_t k : {3u, 5u, 10u}) {
      CCParams<CryptoContextCKKSRNS> params;
      params.SetMultiplicativeDepth(c.depth);
      params.SetScalingModSize(c.scale_bits);
      params.SetScalingTechnique(c.tech);
      params.SetRingDim(ring_dim);
      params.SetBatchSize(slots);
      params.SetSecurityLevel(HEStd_128_classic);
      CryptoContext<DCRTPoly> cc = GenCryptoContext(params);
      cc->Enable(PKE);
      cc->Enable(KEYSWITCH);
      cc->Enable(LEVELEDSHE);
      cc->Enable(MULTIPARTY);

      std::vector<std::vector<double>> updates(k, std::vector<double>(slots));
      std::vector<double> weights(k), sum(slots, 0.0), mean(slots, 0.0);
      double total = 0.0;
      for (uint32_t i = 0; i < k; ++i) total += 100.0 * (i + 1);
      for (uint32_t i = 0; i < k; ++i) {
        weights[i] = 100.0 * (i + 1) / total;
        for (uint32_t j = 0; j < slots; ++j) {
          updates[i][j] = dist(rng);
          sum[j] += updates[i][j];
          mean[j] += weights[i] * updates[i][j];
        }
      }

      // Integer headroom: largest sum of constant vectors that still decrypts
      // correctly (single key, sums only), among the probed magnitudes.
      double max_exact_sum = 0.0;
      {
        const auto probe_keys = cc->KeyGen();
        for (double target : {0.25, 0.4, 0.6, 1.0, 100.0, 500.0, 1e3, 1e4, 1e5, 1e6}) {
          const std::vector<double> constant(slots, target / k);
          Ciphertext<DCRTPoly> agg;
          for (uint32_t i = 0; i < k; ++i) {
            auto ct = cc->Encrypt(probe_keys.publicKey, cc->MakeCKKSPackedPlaintext(constant));
            agg = (i == 0) ? ct : cc->EvalAdd(agg, ct);
          }
          Plaintext out;
          cc->Decrypt(probe_keys.secretKey, agg, &out);
          const auto got = decode(out, slots);
          if (max_diff(got, std::vector<double>(slots, target)) > 1e-3 * target) break;
          max_exact_sum = target;
        }
      }

      for (bool threshold : {false, true}) {
        for (bool weighted : {false, true}) {
          if (weighted && c.depth == 0) continue;
          std::vector<KeyPair<DCRTPoly>> keys;
          keys.push_back(cc->KeyGen());
          if (threshold)
            for (uint32_t i = 1; i < k; ++i)
              keys.push_back(cc->MultipartyKeyGen(keys.back().publicKey));

          Ciphertext<DCRTPoly> agg;
          for (uint32_t i = 0; i < k; ++i) {
            auto ct = cc->Encrypt(keys.back().publicKey, cc->MakeCKKSPackedPlaintext(updates[i]));
            if (weighted) {
              ct = cc->EvalMult(ct, weights[i]);
              if (c.tech == FIXEDMANUAL) ct = cc->Rescale(ct);
            }
            agg = (i == 0) ? ct : cc->EvalAdd(agg, ct);
          }

          auto decrypt = [&] {
            Plaintext out;
            if (threshold) {
              std::vector<Ciphertext<DCRTPoly>> partials(k);
              partials[0] = cc->MultipartyDecryptLead({agg}, keys[0].secretKey)[0];
              for (uint32_t i = 1; i < k; ++i)
                partials[i] = cc->MultipartyDecryptMain({agg}, keys[i].secretKey)[0];
              cc->MultipartyDecryptFusion(partials, &out);
            } else {
              cc->Decrypt(keys[0].secretKey, agg, &out);
            }
            return decode(out, slots);
          };
          const auto first = decrypt();
          const auto second = decrypt();
          csv << c.technique << ',' << c.depth << ',' << c.scale_bits << ',' << k << ','
              << (threshold ? "threshold" : "single") << ',' << (weighted ? "weighted" : "sum")
              << ',' << agg->GetElements()[0].GetNumOfElements() << ','
              << std::log2(agg->GetScalingFactor()) << ',' << max_diff(first, weighted ? mean : sum) << ',' << max_diff(first, second) << ','
              << max_exact_sum << ','
              << std::log2(agg->GetElements()[0].GetModulus().ConvertToDouble()) << '\n';
          csv.flush();
        }
      }
      std::cout << "  " << c.technique << " depth=" << c.depth << " scale=" << c.scale_bits
                << " clients=" << k << "\n";
    }
  }
  std::cout << "[ckks_error_check] wrote " << out_path << "\n";
  return 0;
}
