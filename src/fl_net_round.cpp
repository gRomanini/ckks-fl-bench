// End-to-end federated aggregation round over TCP, one process per party.
//
//   fl_net_round setup  <dir> <num_clients>
//   fl_net_round server <dir> <csv> <port> <num_clients> <mode> <model_dim> <rounds> <profile>
//   fl_net_round client <dir> <host> <port> <id> <mode>
//
// mode is "single" (one shared key pair, every client decrypts the aggregate),
// "threshold" (collective key, collaborative decryption fused by the server) or
// "plain" (no encryption: the unencrypted baseline for the same message flow).
//
// setup reads CKKS_DEPTH (default 1), CKKS_SCALING (OpenFHE default if unset) and
// CKKS_SCALE_BITS (default 40).

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "openfhe.h"
#include "ciphertext-ser.h"
#include "cryptocontext-ser.h"
#include "key/key-ser.h"
#include "scheme/ckksrns/ckksrns-ser.h"

#include "bench_harness.hpp"

using namespace lbcrypto;
using Clock = std::chrono::steady_clock;
using CtVec = std::vector<Ciphertext<DCRTPoly>>;

namespace {

constexpr uint32_t kRingDim = 16384;

enum MsgType : uint8_t { HELLO = 1, START, UPDATE, AGG, PARTIAL, MODEL, ACK, BYE };

double ms_since(Clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

void send_all(int fd, const void* buf, size_t len) {
  const char* p = static_cast<const char*>(buf);
  while (len > 0) {
    ssize_t n = ::send(fd, p, len, MSG_NOSIGNAL);
    if (n <= 0) throw std::runtime_error("send failed");
    p += n;
    len -= static_cast<size_t>(n);
  }
}

void recv_all(int fd, void* buf, size_t len) {
  char* p = static_cast<char*>(buf);
  while (len > 0) {
    ssize_t n = ::recv(fd, p, len, 0);
    if (n <= 0) throw std::runtime_error("recv failed");
    p += n;
    len -= static_cast<size_t>(n);
  }
}

void send_msg(int fd, MsgType type, const std::string& payload) {
  uint8_t t = type;
  uint64_t len = payload.size();
  send_all(fd, &t, sizeof t);
  send_all(fd, &len, sizeof len);
  if (len > 0) send_all(fd, payload.data(), len);
}

std::string recv_msg(int fd, MsgType expected) {
  uint8_t t = 0;
  uint64_t len = 0;
  recv_all(fd, &t, sizeof t);
  recv_all(fd, &len, sizeof len);
  if (t != expected) throw std::runtime_error("unexpected message type");
  std::string payload(len, '\0');
  if (len > 0) recv_all(fd, payload.data(), len);
  return payload;
}

template <typename T>
std::string to_bytes(const T& obj) {
  std::ostringstream ss;
  Serial::Serialize(obj, ss, SerType::BINARY);
  return ss.str();
}

template <typename T>
void from_bytes(const char* data, size_t len, T& obj) {
  std::istringstream ss(std::string(data, len));
  Serial::Deserialize(obj, ss, SerType::BINARY);
}

std::string pack_doubles(const std::vector<double>& v) {
  return std::string(reinterpret_cast<const char*>(v.data()), v.size() * sizeof(double));
}

std::vector<double> unpack_doubles(const char* data, size_t count) {
  std::vector<double> v(count);
  std::memcpy(v.data(), data, count * sizeof(double));
  return v;
}

// Every party can regenerate any client's update, so results can be verified.
std::vector<double> client_update(uint32_t id, uint32_t model_dim) {
  std::mt19937 rng(1000 + id);
  std::uniform_real_distribution<double> dist(-0.1, 0.1);
  std::vector<double> v(model_dim);
  for (auto& x : v) x = dist(rng);
  return v;
}

std::vector<double> decode_all(const std::vector<Plaintext>& pts, uint32_t slots,
                               uint32_t model_dim) {
  std::vector<double> out;
  out.reserve(pts.size() * slots);
  for (const auto& pt : pts) {
    pt->SetLength(slots);
    auto v = pt->GetRealPackedValue();
    out.insert(out.end(), v.begin(), v.end());
  }
  out.resize(model_dim);
  return out;
}

// Generates every key in one process and writes them to a shared directory.
// A deployment would run the key-generation chain between the parties.
int run_setup(const std::string& dir, uint32_t num_clients) {
  const char* depth_env = std::getenv("CKKS_DEPTH");
  const char* scaling_env = std::getenv("CKKS_SCALING");
  const char* bits_env = std::getenv("CKKS_SCALE_BITS");
  CCParams<CryptoContextCKKSRNS> params;
  params.SetMultiplicativeDepth(depth_env && *depth_env ? std::stoul(depth_env) : 1);
  params.SetScalingModSize(bits_env && *bits_env ? std::stoul(bits_env) : 40);
  params.SetRingDim(kRingDim);
  params.SetBatchSize(kRingDim / 2);
  params.SetSecurityLevel(HEStd_128_classic);
  if (scaling_env && *scaling_env)
    params.SetScalingTechnique(convertToScalingTechnique(std::string(scaling_env)));
  CryptoContext<DCRTPoly> cc = GenCryptoContext(params);
  cc->Enable(PKE);
  cc->Enable(KEYSWITCH);
  cc->Enable(LEVELEDSHE);
  cc->Enable(MULTIPARTY);

  bool ok = Serial::SerializeToFile(dir + "/cc.bin", cc, SerType::BINARY);

  auto single = cc->KeyGen();
  ok &= Serial::SerializeToFile(dir + "/pk_single.bin", single.publicKey, SerType::BINARY);
  ok &= Serial::SerializeToFile(dir + "/sk_single.bin", single.secretKey, SerType::BINARY);

  std::vector<KeyPair<DCRTPoly>> kps;
  kps.push_back(cc->KeyGen());
  for (uint32_t i = 1; i < num_clients; ++i)
    kps.push_back(cc->MultipartyKeyGen(kps.back().publicKey));
  ok &= Serial::SerializeToFile(dir + "/pk_threshold.bin", kps.back().publicKey,
                                SerType::BINARY);
  for (uint32_t i = 0; i < num_clients; ++i)
    ok &= Serial::SerializeToFile(dir + "/sk_threshold_" + std::to_string(i) + ".bin",
                                  kps[i].secretKey, SerType::BINARY);
  if (!ok) {
    std::cerr << "setup: failed to write key material to " << dir << "\n";
    return 1;
  }
  std::cout << "[fl_net_round] setup done for " << num_clients << " clients\n";
  return 0;
}

int connect_retry(const std::string& host, const std::string& port) {
  for (int attempt = 0; attempt < 120; ++attempt) {
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) == 0) {
      int fd = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
      if (fd >= 0 && ::connect(fd, res->ai_addr, res->ai_addrlen) == 0) {
        freeaddrinfo(res);
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        return fd;
      }
      if (fd >= 0) ::close(fd);
      freeaddrinfo(res);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
  }
  throw std::runtime_error("could not connect to server");
}

int run_client(const std::string& dir, const std::string& host, const std::string& port,
               uint32_t id, const std::string& mode) {
  const bool threshold = (mode == "threshold");
  const bool plain = (mode == "plain");
  CryptoContext<DCRTPoly> cc;
  PublicKey<DCRTPoly> pk;
  PrivateKey<DCRTPoly> sk;
  uint32_t slots = 0;
  if (!plain) {
    bool ok = Serial::DeserializeFromFile(dir + "/cc.bin", cc, SerType::BINARY);
    ok &= Serial::DeserializeFromFile(dir + "/pk_" + mode + ".bin", pk, SerType::BINARY);
    ok &= Serial::DeserializeFromFile(
        dir + (threshold ? "/sk_threshold_" + std::to_string(id) : std::string("/sk_single")) +
            ".bin",
        sk, SerType::BINARY);
    if (!ok) {
      std::cerr << "client " << id << ": failed to load key material\n";
      return 1;
    }
    slots = cc->GetRingDimension() / 2;
  }

  int fd = connect_retry(host, port);
  send_msg(fd, HELLO, std::string(reinterpret_cast<const char*>(&id), sizeof id));

  for (;;) {
    uint8_t t = 0;
    uint64_t len = 0;
    recv_all(fd, &t, sizeof t);
    recv_all(fd, &len, sizeof len);
    if (t == BYE) break;
    if (t != START || len != 2 * sizeof(uint32_t)) throw std::runtime_error("bad START");
    uint32_t hdr[2];
    recv_all(fd, hdr, sizeof hdr);
    const uint32_t model_dim = hdr[0], num_clients = hdr[1];

    const std::vector<double> update = client_update(id, model_dim);

    if (plain) {
      send_msg(fd, UPDATE, pack_doubles({0.0, 0.0}) + pack_doubles(update));
      recv_msg(fd, MODEL);
      send_msg(fd, ACK, "");
      continue;
    }

    auto t0 = Clock::now();
    CtVec cts;
    for (size_t off = 0; off < update.size(); off += slots) {
      const size_t end = std::min<size_t>(off + slots, update.size());
      std::vector<double> chunk(update.begin() + off, update.begin() + end);
      cts.push_back(cc->Encrypt(pk, cc->MakeCKKSPackedPlaintext(chunk)));
    }
    const double encrypt_ms = ms_since(t0);
    t0 = Clock::now();
    const std::string ct_bytes = to_bytes(cts);
    const double serialize_ms = ms_since(t0);
    send_msg(fd, UPDATE, pack_doubles({encrypt_ms, serialize_ms}) + ct_bytes);

    const std::string agg_bytes = recv_msg(fd, AGG);
    t0 = Clock::now();
    CtVec agg;
    from_bytes(agg_bytes.data(), agg_bytes.size(), agg);
    const double deserialize_ms = ms_since(t0);

    if (threshold) {
      t0 = Clock::now();
      CtVec partial = (id == 0) ? cc->MultipartyDecryptLead(agg, sk)
                                : cc->MultipartyDecryptMain(agg, sk);
      const double partial_ms = ms_since(t0);
      send_msg(fd, PARTIAL, pack_doubles({deserialize_ms, partial_ms}) + to_bytes(partial));
      recv_msg(fd, MODEL);
      send_msg(fd, ACK, "");
    } else {
      t0 = Clock::now();
      std::vector<Plaintext> pts(agg.size());
      for (size_t j = 0; j < agg.size(); ++j) cc->Decrypt(sk, agg[j], &pts[j]);
      const double decrypt_ms = ms_since(t0);
      const std::vector<double> got = decode_all(pts, slots, model_dim);
      std::vector<double> ref(model_dim, 0.0);
      for (uint32_t c = 0; c < num_clients; ++c) {
        const auto u = client_update(c, model_dim);
        for (uint32_t i = 0; i < model_dim; ++i) ref[i] += u[i];
      }
      double max_err = 0.0;
      for (uint32_t i = 0; i < model_dim; ++i)
        max_err = std::max(max_err, std::fabs(got[i] - ref[i]));
      send_msg(fd, ACK, pack_doubles({deserialize_ms, decrypt_ms, max_err}));
    }
  }
  ::close(fd);
  return 0;
}

template <typename Fn>
void for_each_client(uint32_t n, Fn fn) {
  std::vector<std::thread> threads;
  std::vector<std::string> errors(n);
  for (uint32_t c = 0; c < n; ++c)
    threads.emplace_back([&, c] {
      try {
        fn(c);
      } catch (const std::exception& e) {
        errors[c] = e.what();
      }
    });
  for (auto& t : threads) t.join();
  for (const auto& e : errors)
    if (!e.empty()) throw std::runtime_error(e);
}

double mean(const std::vector<double>& v) {
  double s = 0;
  for (double x : v) s += x;
  return v.empty() ? 0 : s / v.size();
}

int run_server(const std::string& dir, const std::string& csv_path, uint16_t port,
               uint32_t num_clients, const std::string& mode, uint32_t model_dim,
               int rounds, const std::string& profile) {
  const bool threshold = (mode == "threshold");
  const bool plain = (mode == "plain");
  CryptoContext<DCRTPoly> cc;
  if (!plain && !Serial::DeserializeFromFile(dir + "/cc.bin", cc, SerType::BINARY)) {
    std::cerr << "server: failed to load crypto context\n";
    return 1;
  }
  const uint32_t slots = plain ? 0 : cc->GetRingDimension() / 2;
  const uint32_t num_ct =
      plain ? 0 : static_cast<uint32_t>(std::ceil(double(model_dim) / slots));

  int lfd = ::socket(AF_INET, SOCK_STREAM, 0);
  int one = 1;
  setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = INADDR_ANY;
  addr.sin_port = htons(port);
  if (::bind(lfd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 ||
      ::listen(lfd, 64) != 0) {
    std::cerr << "server: bind/listen failed\n";
    return 1;
  }

  std::vector<int> fds(num_clients, -1);
  for (uint32_t i = 0; i < num_clients; ++i) {
    int fd = ::accept(lfd, nullptr, nullptr);
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    const std::string hello = recv_msg(fd, HELLO);
    uint32_t id = 0;
    std::memcpy(&id, hello.data(), sizeof id);
    if (id >= num_clients || fds[id] != -1) throw std::runtime_error("bad client id");
    fds[id] = fd;
  }

  bool new_file = true;
  {
    std::ifstream probe(csv_path);
    new_file = !probe.good() || probe.peek() == std::ifstream::traits_type::eof();
  }
  std::ofstream csv(csv_path, std::ios::app);
  if (new_file)
    csv << "target,profile,mode,ring_dim,model_dim,num_clients,num_ciphertexts,round,"
           "total_ms,upload_ms,server_deserialize_ms,aggregate_ms,decrypt_phase_ms,"
           "fusion_ms,broadcast_ms,client_encrypt_ms,client_serialize_ms,"
           "client_deserialize_ms,client_decrypt_ms,bytes_up,bytes_aggregate_down,"
           "bytes_partial_up,bytes_model_down,max_abs_err\n";

  std::cout << "[fl_net_round] server profile=" << profile << " mode=" << mode
            << " model_dim=" << model_dim << " clients=" << num_clients << "\n";

  std::vector<double> ref(model_dim, 0.0);
  for (uint32_t c = 0; c < num_clients; ++c) {
    const auto u = client_update(c, model_dim);
    for (uint32_t i = 0; i < model_dim; ++i) ref[i] += u[i];
  }

  // Round 0 is a warm-up (TCP slow start, lazy initialization) and is not recorded.
  for (int r = 0; r <= rounds; ++r) {
    const uint32_t hdr[2] = {model_dim, num_clients};
    const std::string start(reinterpret_cast<const char*>(hdr), sizeof hdr);

    std::vector<std::string> updates(num_clients);
    const auto t_round = Clock::now();
    for_each_client(num_clients, [&](uint32_t c) {
      send_msg(fds[c], START, start);
      updates[c] = recv_msg(fds[c], UPDATE);
    });
    const double upload_ms = ms_since(t_round);

    const size_t stats_len = 2 * sizeof(double);

    if (plain) {
      auto tp = Clock::now();
      size_t bytes_plain_up = 0;
      std::vector<double> sum(model_dim, 0.0);
      for (uint32_t c = 0; c < num_clients; ++c) {
        bytes_plain_up += updates[c].size() - stats_len;
        const auto u = unpack_doubles(updates[c].data() + stats_len, model_dim);
        for (uint32_t i = 0; i < model_dim; ++i) sum[i] += u[i];
      }
      const double plain_aggregate_ms = ms_since(tp);
      double plain_err = 0;
      for (uint32_t i = 0; i < model_dim; ++i)
        plain_err = std::max(plain_err, std::fabs(sum[i] - ref[i]));
      tp = Clock::now();
      const std::string sum_bytes = pack_doubles(sum);
      for_each_client(num_clients, [&](uint32_t c) {
        send_msg(fds[c], MODEL, sum_bytes);
        recv_msg(fds[c], ACK);
      });
      const double plain_broadcast_ms = ms_since(tp);
      const double plain_total_ms = ms_since(t_round);
      if (r == 0) continue;
      csv << bench::target() << ',' << profile << ',' << mode << ",0," << model_dim << ','
          << num_clients << ",0," << r << ',' << plain_total_ms << ',' << upload_ms << ",0,"
          << plain_aggregate_ms << ",0,0," << plain_broadcast_ms << ",0,0,0,0,"
          << bytes_plain_up << ",0,0," << sum_bytes.size() * num_clients << ','
          << plain_err << '\n';
      csv.flush();
      std::cout << "  round " << r << ": " << plain_total_ms << " ms\n";
      continue;
    }

    std::vector<double> enc_ms, ser_ms;
    size_t bytes_up = 0;
    auto t0 = Clock::now();
    std::vector<CtVec> enc(num_clients);
    for (uint32_t c = 0; c < num_clients; ++c) {
      const auto s = unpack_doubles(updates[c].data(), 2);
      enc_ms.push_back(s[0]);
      ser_ms.push_back(s[1]);
      bytes_up += updates[c].size() - stats_len;
      from_bytes(updates[c].data() + stats_len, updates[c].size() - stats_len, enc[c]);
      updates[c].clear();
    }
    const double server_deser_ms = ms_since(t0);

    // Clients weight their updates before encrypting, so the server only adds.
    t0 = Clock::now();
    CtVec agg = enc[0];
    for (uint32_t c = 1; c < num_clients; ++c)
      for (uint32_t j = 0; j < num_ct; ++j) agg[j] = cc->EvalAdd(agg[j], enc[c][j]);
    const double aggregate_ms = ms_since(t0);
    enc.clear();

    const auto t_dec = Clock::now();
    const std::string agg_bytes = to_bytes(agg);
    std::vector<std::string> replies(num_clients);
    for_each_client(num_clients, [&](uint32_t c) {
      send_msg(fds[c], AGG, agg_bytes);
      replies[c] = recv_msg(fds[c], threshold ? PARTIAL : ACK);
    });

    std::vector<double> deser_ms, dec_ms;
    size_t bytes_partial = 0, bytes_model = 0;
    double fusion_ms = 0, broadcast_ms = 0, max_err = 0, decrypt_phase_ms = 0;
    if (threshold) {
      t0 = Clock::now();
      std::vector<CtVec> partials(num_clients);
      for (uint32_t c = 0; c < num_clients; ++c) {
        const auto s = unpack_doubles(replies[c].data(), 2);
        deser_ms.push_back(s[0]);
        dec_ms.push_back(s[1]);
        bytes_partial += replies[c].size() - stats_len;
        from_bytes(replies[c].data() + stats_len, replies[c].size() - stats_len,
                   partials[c]);
      }
      std::vector<Plaintext> pts(num_ct);
      for (uint32_t j = 0; j < num_ct; ++j) {
        CtVec shares(num_clients);
        for (uint32_t c = 0; c < num_clients; ++c) shares[c] = partials[c][j];
        cc->MultipartyDecryptFusion(shares, &pts[j]);
      }
      const std::vector<double> model = decode_all(pts, slots, model_dim);
      fusion_ms = ms_since(t0);
      decrypt_phase_ms = ms_since(t_dec);

      for (uint32_t i = 0; i < model_dim; ++i)
        max_err = std::max(max_err, std::fabs(model[i] - ref[i]));

      t0 = Clock::now();
      const std::string model_bytes = pack_doubles(model);
      bytes_model = model_bytes.size() * num_clients;
      for_each_client(num_clients, [&](uint32_t c) {
        send_msg(fds[c], MODEL, model_bytes);
        recv_msg(fds[c], ACK);
      });
      broadcast_ms = ms_since(t0);
    } else {
      decrypt_phase_ms = ms_since(t_dec);
      for (uint32_t c = 0; c < num_clients; ++c) {
        const auto s = unpack_doubles(replies[c].data(), 3);
        deser_ms.push_back(s[0]);
        dec_ms.push_back(s[1]);
        max_err = std::max(max_err, s[2]);
      }
    }
    const double total_ms = ms_since(t_round);

    if (r == 0) continue;
    csv << bench::target() << ',' << profile << ',' << mode << ',' << cc->GetRingDimension()
        << ',' << model_dim << ',' << num_clients << ',' << num_ct << ',' << r << ','
        << total_ms << ',' << upload_ms << ',' << server_deser_ms << ',' << aggregate_ms
        << ',' << decrypt_phase_ms << ',' << fusion_ms << ',' << broadcast_ms << ','
        << mean(enc_ms) << ',' << mean(ser_ms) << ',' << mean(deser_ms) << ','
        << mean(dec_ms) << ',' << bytes_up << ',' << agg_bytes.size() * num_clients << ','
        << bytes_partial << ',' << bytes_model << ',' << max_err << '\n';
    csv.flush();
    std::cout << "  round " << r << ": " << total_ms << " ms\n";
  }

  for (int fd : fds) {
    send_msg(fd, BYE, "");
    ::close(fd);
  }
  ::close(lfd);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const std::string role = (argc > 1) ? argv[1] : "";
    if (role == "setup" && argc == 4)
      return run_setup(argv[2], static_cast<uint32_t>(std::stoul(argv[3])));
    if (role == "server" && argc == 10)
      return run_server(argv[2], argv[3], static_cast<uint16_t>(std::stoul(argv[4])),
                        static_cast<uint32_t>(std::stoul(argv[5])), argv[6],
                        static_cast<uint32_t>(std::stoul(argv[7])), std::stoi(argv[8]),
                        argv[9]);
    if (role == "client" && argc == 7)
      return run_client(argv[2], argv[3], argv[4],
                        static_cast<uint32_t>(std::stoul(argv[5])), argv[6]);
    std::cerr << "usage: fl_net_round setup|server|client ... (see source header)\n";
    return 2;
  } catch (const std::exception& e) {
    std::cerr << "fl_net_round: " << e.what() << "\n";
    return 1;
  }
}
