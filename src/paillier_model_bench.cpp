// Paillier (additively homomorphic, integer-only, no packing) baseline for the
// same federated-averaging round measured by ckks_model_bench. Paillier matches
// FedAvg's additive structure but lacks SIMD packing and native real support,
// so each model parameter becomes one ciphertext. A 3072-bit modulus is used to
// match the 128-bit classical security of the CKKS contexts (NIST SP 800-57).
//
// Round phases use the standard optimizations that do not change the scheme:
// CRT decryption and a 40-bit fixed-point scale (the same 2^40 as CKKS). The
// textbook decryption and an encryption with r^n precomputed offline are also
// reported as primitives. Value packing (e.g. BatchCrypt) is not implemented.

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include <gmp.h>

#include "bench_harness.hpp"

namespace {

constexpr int kModulusBits = 3072;   // ~128-bit classical security
constexpr int kFixedPointBits = 40;  // fixed-point scale for real -> integer (2^40, as CKKS)
constexpr int kWeightBits = 32;      // fixed-point scale for the FedAvg weights

// RAII wrapper so GMP integers can live in std::vector (mpz_t is a C array).
struct Z {
  mpz_t v;
  Z() { mpz_init(v); }
  Z(const Z& o) { mpz_init(v); mpz_set(v, o.v); }
  Z(Z&& o) noexcept { v[0] = o.v[0]; mpz_init(o.v); }
  Z& operator=(const Z& o) { mpz_set(v, o.v); return *this; }
  Z& operator=(Z&& o) noexcept { mpz_swap(v, o.v); return *this; }
  ~Z() { mpz_clear(v); }
};

struct PaillierKey {
  mpz_t n, n2, lambda, mu;  // public: n, n2; private: lambda, mu (g = n + 1)
  // CRT decryption material: p, q, p^2, q^2, h_p, h_q and q^{-1} mod p.
  mpz_t p, q, p2, q2, hp, hq, qinv;
  size_t ct_bytes;          // serialized ciphertext size (a residue mod n^2)
};

void key_init(PaillierKey& k) {
  mpz_inits(k.n, k.n2, k.lambda, k.mu, k.p, k.q, k.p2, k.q2, k.hp, k.hq,
            k.qinv, nullptr);
}

void key_clear(PaillierKey& k) {
  mpz_clears(k.n, k.n2, k.lambda, k.mu, k.p, k.q, k.p2, k.q2, k.hp, k.hq,
             k.qinv, nullptr);
}

// h = L_s(g^(s-1) mod s^2)^{-1} mod s for s in {p, q}, with g = n + 1.
static void crt_h(mpz_t h, const mpz_t s, const mpz_t s2, const mpz_t n) {
  mpz_t g, e, x;
  mpz_inits(g, e, x, nullptr);
  mpz_add_ui(g, n, 1);
  mpz_sub_ui(e, s, 1);
  mpz_powm(x, g, e, s2);
  mpz_sub_ui(x, x, 1);
  mpz_divexact(x, x, s);
  mpz_invert(h, x, s);
  mpz_clears(g, e, x, nullptr);
}

void keygen(PaillierKey& k, gmp_randstate_t st) {
  mpz_t p1, q1;
  mpz_inits(p1, q1, nullptr);
  const int prime_bits = kModulusBits / 2;
  do {
    mpz_urandomb(k.p, st, prime_bits);
    mpz_setbit(k.p, prime_bits - 1);
    mpz_nextprime(k.p, k.p);
    mpz_urandomb(k.q, st, prime_bits);
    mpz_setbit(k.q, prime_bits - 1);
    mpz_nextprime(k.q, k.q);
    mpz_mul(k.n, k.p, k.q);
  } while (mpz_cmp(k.p, k.q) == 0 ||
           mpz_sizeinbase(k.n, 2) != static_cast<size_t>(kModulusBits));

  mpz_mul(k.n2, k.n, k.n);
  mpz_sub_ui(p1, k.p, 1);
  mpz_sub_ui(q1, k.q, 1);
  mpz_lcm(k.lambda, p1, q1);
  // With g = n + 1, L(g^lambda mod n^2) = lambda, so mu = lambda^{-1} mod n.
  mpz_invert(k.mu, k.lambda, k.n);

  mpz_mul(k.p2, k.p, k.p);
  mpz_mul(k.q2, k.q, k.q);
  crt_h(k.hp, k.p, k.p2, k.n);
  crt_h(k.hq, k.q, k.q2, k.n);
  mpz_invert(k.qinv, k.q, k.p);

  k.ct_bytes = (mpz_sizeinbase(k.n2, 2) + 7) / 8;
  mpz_clears(p1, q1, nullptr);
}

// c = (1 + m*n) * r^n mod n^2, with r drawn from Z*_n.
void encrypt(mpz_t c, const mpz_t m, const PaillierKey& k, gmp_randstate_t st) {
  mpz_t r, tmp;
  mpz_inits(r, tmp, nullptr);
  do {
    mpz_urandomm(r, st, k.n);
  } while (mpz_sgn(r) == 0);
  mpz_powm(c, r, k.n, k.n2);  // r^n mod n^2
  mpz_mul(tmp, m, k.n);       // m*n
  mpz_add_ui(tmp, tmp, 1);    // 1 + m*n
  mpz_mul(c, c, tmp);
  mpz_mod(c, c, k.n2);
  mpz_clears(r, tmp, nullptr);
}

// Homomorphic addition is modular multiplication of ciphertexts.
inline void hadd(mpz_t acc, const mpz_t c, const mpz_t n2) {
  mpz_mul(acc, acc, c);
  mpz_mod(acc, acc, n2);
}

// m = L(c^lambda mod n^2) * mu mod n, L(x) = (x - 1) / n.
void decrypt(mpz_t m, const mpz_t c, const PaillierKey& k) {
  mpz_t x;
  mpz_init(x);
  mpz_powm(x, c, k.lambda, k.n2);
  mpz_sub_ui(x, x, 1);
  mpz_div(x, x, k.n);
  mpz_mul(m, x, k.mu);
  mpz_mod(m, m, k.n);
  mpz_clear(x);
}

// Same encryption with r^n mod n^2 precomputed offline (rn): only the online
// part, (1 + m*n) * rn mod n^2, remains on the critical path.
void encrypt_precomp(mpz_t c, const mpz_t m, const mpz_t rn, const PaillierKey& k) {
  mpz_mul(c, m, k.n);
  mpz_add_ui(c, c, 1);
  mpz_mul(c, c, rn);
  mpz_mod(c, c, k.n2);
}

// CRT decryption (Paillier 1999, Sec. 7): m_s = L_s(c^(s-1) mod s^2) * h_s mod s
// for s in {p, q}, recombined with m = m_q + q * ((m_p - m_q) * q^{-1} mod p).
void decrypt_crt(mpz_t m, const mpz_t c, const PaillierKey& k) {
  mpz_t mp, mq, e, t;
  mpz_inits(mp, mq, e, t, nullptr);
  mpz_sub_ui(e, k.p, 1);
  mpz_powm(mp, c, e, k.p2);
  mpz_sub_ui(mp, mp, 1);
  mpz_divexact(mp, mp, k.p);
  mpz_mul(mp, mp, k.hp);
  mpz_mod(mp, mp, k.p);

  mpz_sub_ui(e, k.q, 1);
  mpz_powm(mq, c, e, k.q2);
  mpz_sub_ui(mq, mq, 1);
  mpz_divexact(mq, mq, k.q);
  mpz_mul(mq, mq, k.hq);
  mpz_mod(mq, mq, k.q);

  mpz_sub(t, mp, mq);
  mpz_mul(t, t, k.qinv);
  mpz_mod(t, t, k.p);
  mpz_mul(t, t, k.q);
  mpz_add(m, mq, t);
  mpz_clears(mp, mq, e, t, nullptr);
}

// Signed real -> integer residue mod n (negatives wrap to n + m).
void encode(mpz_t out, double x, const mpz_t n) {
  double scaled = std::round(std::ldexp(x, kFixedPointBits));
  mpz_set_d(out, std::fabs(scaled));
  if (scaled < 0) mpz_sub(out, n, out);
}

// Inverse of encode for the aggregated value (centered around 0); scale_bits
// is the total fixed-point scale of the value (values times weights).
double decode(const mpz_t m, const mpz_t n, int scale_bits) {
  mpz_t half, signed_m;
  mpz_inits(half, signed_m, nullptr);
  mpz_fdiv_q_ui(half, n, 2);
  if (mpz_cmp(m, half) > 0)
    mpz_sub(signed_m, m, n);  // negative branch
  else
    mpz_set(signed_m, m);
  double v = mpz_get_d(signed_m);
  mpz_clears(half, signed_m, nullptr);
  return std::ldexp(v, -scale_bits);
}

struct Config {
  uint32_t model_dim;
  uint32_t num_clients;
};

}  // namespace

int main(int argc, char** argv) {
  const std::string out_path =
      (argc > 1) ? argv[1] : "results/paillier_model_bench.csv";

  std::ofstream csv(out_path);
  csv << "target,scheme,modulus_bits,model_dim,num_clients,num_ciphertexts,"
         "phase,mean_ms,median_ms,min_ms,max_ms,stddev_ms,cpu_user_ms,"
         "cpu_sys_ms,repeats,peak_rss_kb,current_rss_kb,bytes_per_client,"
         "bytes_total_round,max_abs_err,mean_abs_err\n";

  std::cout << "[paillier_model_bench] target=" << bench::target()
            << "  output=" << out_path << "\n";

  // Paillier has no packing: each parameter is one modular exponentiation, so
  // costs scale linearly with the model dimension. Dimensions are capped and
  // the linear per-primitive cost is emitted so larger models extrapolate.
  std::vector<Config> configs = {
      {1000, 5}, {7850, 5},  // MNIST logistic regression is d = 7850
  };
  if (bench::quick()) configs = {{200, 5}};

  gmp_randstate_t st;
  gmp_randinit_mt(st);
  gmp_randseed_ui(st, 987);

  // Key generation is timed on throwaway keys; the benchmark key is separate.
  bench::TimeStats keygen_ts = bench::measure([&] {
    PaillierKey tmp;
    key_init(tmp);
    keygen(tmp, st);
    key_clear(tmp);
  }, 3, 1);
  PaillierKey key;
  key_init(key);
  keygen(key, st);

  std::mt19937 rng(987);
  std::uniform_real_distribution<double> dist(-0.1, 0.1);

  auto emit = [&](const Config& cfg, const std::string& phase,
                  const bench::TimeStats& ts, long bytes_client,
                  long bytes_round, double max_err = -1, double mean_err = -1) {
    csv << bench::target() << ",paillier," << kModulusBits << ','
        << cfg.model_dim << ',' << cfg.num_clients << ',' << cfg.model_dim << ','
        << phase << ',' << ts.mean_ms << ',' << ts.median_ms << ',' << ts.min_ms
        << ',' << ts.max_ms << ',' << ts.stddev_ms << ',' << ts.cpu_user_ms
        << ',' << ts.cpu_sys_ms << ',' << ts.repeats << ','
        << bench::peak_rss_kb() << ',' << bench::current_rss_kb() << ','
        << bytes_client << ',' << bytes_round << ',';
    if (max_err < 0)
      csv << ",\n";
    else
      csv << max_err << ',' << mean_err << '\n';
    csv.flush();
  };

  // Single-primitive cost (one parameter), reported once and reused to reason
  // about model dimensions too large to run end to end.
  {
    Z m, c, c2, d, rn, r;
    mpz_set_ui(m.v, 12345);
    emit({1, 1}, "primitive_encrypt",
         bench::measure([&] { encrypt(c.v, m.v, key, st); }, 50, 5),
         key.ct_bytes, key.ct_bytes);
    do {
      mpz_urandomm(r.v, st, key.n);
    } while (mpz_sgn(r.v) == 0);
    mpz_powm(rn.v, r.v, key.n, key.n2);
    emit({1, 1}, "primitive_encrypt_precomp",
         bench::measure([&] { encrypt_precomp(c2.v, m.v, rn.v, key); }, 200, 20),
         key.ct_bytes, key.ct_bytes);
    encrypt(c2.v, m.v, key, st);
    emit({1, 1}, "primitive_add",
         bench::measure([&] { hadd(c.v, c2.v, key.n2); }, 200, 20), key.ct_bytes,
         key.ct_bytes);
    Z w;
    mpz_set_ui(w.v, 0xFFFFFFFFu);  // a 32-bit fixed-point weight
    emit({1, 1}, "primitive_mult_scalar",
         bench::measure([&] { mpz_powm(d.v, c2.v, w.v, key.n2); }, 200, 20),
         key.ct_bytes, key.ct_bytes);
    emit({1, 1}, "primitive_decrypt",
         bench::measure([&] { decrypt(d.v, c.v, key); }, 50, 5), key.ct_bytes,
         key.ct_bytes);
    emit({1, 1}, "primitive_decrypt_crt",
         bench::measure([&] { decrypt_crt(d.v, c.v, key); }, 50, 5), key.ct_bytes,
         key.ct_bytes);
    // Sanity check: both decryptions agree.
    Z d2;
    decrypt(d.v, c2.v, key);
    decrypt_crt(d2.v, c2.v, key);
    if (mpz_cmp(d.v, d2.v) != 0) {
      std::cerr << "CRT decryption mismatch\n";
      return 1;
    }
  }
  emit({1, 1}, "keygen", keygen_ts, key.ct_bytes, key.ct_bytes);

  for (const auto& cfg : configs) {
    const long bytes_client =
        static_cast<long>(cfg.model_dim) * static_cast<long>(key.ct_bytes);
    const long bytes_round = bytes_client * cfg.num_clients;

    std::cout << "  model_dim=" << cfg.model_dim
              << " clients=" << cfg.num_clients << " ct_bytes=" << key.ct_bytes
              << "\n";

    // FedAvg weights w_c = n_c / sum(n) (same as ckks_model_bench), quantized
    // to kWeightBits so the aggregation is prod_c ct_c^{w_c} mod n^2.
    std::vector<double> weights(cfg.num_clients);
    double n_total = 0.0;
    for (uint32_t c = 0; c < cfg.num_clients; ++c) n_total += 100.0 * (c + 1);
    std::vector<Z> wq(cfg.num_clients);
    double wq_sum = 0.0;
    for (uint32_t c = 0; c < cfg.num_clients; ++c) {
      weights[c] = 100.0 * (c + 1) / n_total;
      const double q = std::round(std::ldexp(weights[c], kWeightBits));
      mpz_set_d(wq[c].v, q);
      wq_sum += q;
    }

    // One client's real update. Because each Paillier encryption is a separate
    // 3072-bit modular exponentiation (~30 ms), encrypting every client would
    // dominate wall time without changing the measured costs: aggregation cost
    // depends only on the number of homomorphic operations, not on the operand
    // values. The other clients are therefore represented by the same encrypted
    // update, and correctness is still checked against the plaintext result.
    std::vector<double> model0(cfg.model_dim);
    for (auto& x : model0) x = dist(rng);
    std::vector<Z> enc_pt(cfg.model_dim);
    for (uint32_t i = 0; i < cfg.model_dim; ++i)
      encode(enc_pt[i].v, model0[i], key.n);

    std::vector<Z> ct0(cfg.model_dim);
    emit(cfg, "encrypt_model", bench::measure([&] {
           for (uint32_t i = 0; i < cfg.model_dim; ++i)
             encrypt(ct0[i].v, enc_pt[i].v, key, st);
         }, 1, 0), bytes_client, bytes_round);

    // Weighted aggregation: one exponentiation by the client's weight and one
    // modular multiplication per client and parameter.
    std::vector<Z> agg(cfg.model_dim);
    emit(cfg, "aggregate_round", bench::measure([&] {
           Z t;
           for (uint32_t i = 0; i < cfg.model_dim; ++i) {
             mpz_powm(agg[i].v, ct0[i].v, wq[0].v, key.n2);
             for (uint32_t c = 1; c < cfg.num_clients; ++c) {
               mpz_powm(t.v, ct0[i].v, wq[c].v, key.n2);
               hadd(agg[i].v, t.v, key.n2);
             }
           }
         }, 1, 0), bytes_client, bytes_round);

    std::vector<Z> agg_sum(cfg.model_dim);
    emit(cfg, "aggregate_round_unweighted", bench::measure([&] {
           for (uint32_t i = 0; i < cfg.model_dim; ++i) {
             mpz_set(agg_sum[i].v, ct0[i].v);
             for (uint32_t c = 1; c < cfg.num_clients; ++c)
               hadd(agg_sum[i].v, ct0[i].v, key.n2);
           }
         }, 1, 0), bytes_client, bytes_round);

    std::vector<Z> dec(cfg.model_dim);
    emit(cfg, "decrypt_round", bench::measure([&] {
           for (uint32_t i = 0; i < cfg.model_dim; ++i)
             decrypt_crt(dec[i].v, agg[i].v, key);
         }, 1, 0), bytes_client, bytes_round);

    // Quantization error vs the weighted plaintext result. All clients carry
    // the same update, so the reference is model0 * sum(w_c) with the quantized
    // weights (isolating the error of the 2^40 value scale).
    double max_err = 0.0, sum_err = 0.0;
    for (uint32_t i = 0; i < cfg.model_dim; ++i) {
      const double ref = model0[i] * std::ldexp(wq_sum, -kWeightBits);
      const double e = std::fabs(decode(dec[i].v, key.n, kFixedPointBits + kWeightBits) - ref);
      max_err = std::max(max_err, e);
      sum_err += e;
    }
    emit(cfg, "approx_error", bench::TimeStats{}, bytes_client, bytes_round,
         max_err, sum_err / cfg.model_dim);
  }

  key_clear(key);
  gmp_randclear(st);
  std::cout << "[paillier_model_bench] done.\n";
  return 0;
}
