/*
Unofficial Duino-Coin PC Miner, codename `duino-c++`.
By `Tr43212`, written in C++.

Only Linux is supported. (I don't have a Windows machine,
                          so i can't test.)

Build: run `build.sh`
Dependencies: `cpr` (https://github.com/libcpr/cpr)

Credis to:
- `nlohmann` for `json.hpp` (https://github.com/nlohmann/json).
- `kauefraga` for `colors.hpp` (https://github.com/kauefraga/cpp-colors).
- `Fabian Sauter`,
  `Killian Traub` for `cpr`.

License: MIT
*/

#include <iostream>
#include <fstream>
#include <format>
#include <string>
#include <thread>
#include <vector>
#include <cstdio>
#include <charconv>
#include <sched.h>
#include <chrono>
#include <atomic>
#include <csignal>

#include <sys/socket.h>
#include <arpa/inet.h>
#include <cpr/cpr.h>
#include <openssl/evp.h>

#include "json.hpp"
#include "util.hpp"
#include "colors.hpp"

using Json = nlohmann::json;
using Response = cpr::Response;
using ull = unsigned long long;

struct sockaddr_in pool;
struct timeval timeout;

std::string username;
std::string mining_key;
std::string difficulty;
std::string identifier;
        int threads;

int accepted_shares = 0;
int rejected_shares = 0;
int total_shares    = 0;

std::atomic<bool> running = true;

void pretty_print(std::string msg,
                  std::string prefix = "",
                  bool cr = false) {
    std::string output = std::format("{}{}{}:: {}{}{}", style::bold, prefix, fore::cyan, fore::white, msg, style::reset);
    if (cr) {
        output = "\r" + output;
    } std::cout << output << std::endl;
}

void pretty_error(std::string msg,
                  std::string prefix = "") {
    std::cerr << std::format("{}{}{}:: {}{}{}", style::bold, prefix, fore::red, fore::white, msg, style::reset) << "\n"; 
}

void handle_sigint(int) {
    running = false;
    pretty_print(std::format("Mining stopped at {}.", util::get_datetime()), "", true);
}


inline unsigned char hex_val(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    } if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    } if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    } return 0;
}

std::vector<unsigned char> hex_to_bytes(const std::string& hex) {
    std::vector<unsigned char> out(hex.size() / 2);

    for (size_t i = 0; i < out.size(); i++) {
        out[i] = (hex_val(hex[2 * i]) << 4) | hex_val(hex[2 * i + 1]);
    }

    return out;
}

// DUCO-S1 ripped from libducohasher's Rust source code.
// Modified, faster.
ull fast_hash(const std::string& base_string,
              const std::string& expected_hash_hex,
              ull difficulty) {
    std::vector<unsigned char> target_bin = hex_to_bytes(expected_hash_hex);
    if (target_bin.size() != 20) {
        return -1;
    }

    EVP_MD_CTX* base_ctx = EVP_MD_CTX_new();
    EVP_DigestInit_ex(base_ctx, EVP_sha1(), nullptr);
    EVP_DigestUpdate(base_ctx, base_string.c_str(), base_string.size());

    EVP_MD_CTX* working_ctx = EVP_MD_CTX_new();
    char buffer[32];
    unsigned char raw_result[20];
    unsigned int out_len = 0;
    ull limit = (100ULL * difficulty + 1ULL);

    for (ull nonce = 0; nonce < limit; ++nonce) {
        if (!running) {
            return 0;
        }

        EVP_MD_CTX_copy_ex(working_ctx, base_ctx);

        auto [ptr, ec] = std::to_chars(buffer, buffer + sizeof(buffer), nonce);
        int len = ptr - buffer; 

        EVP_DigestUpdate(working_ctx, buffer, len);
        EVP_DigestFinal_ex(working_ctx, raw_result, &out_len);

        if (std::memcmp(raw_result, target_bin.data(), 20) == 0) {
            EVP_MD_CTX_free(working_ctx);
            EVP_MD_CTX_free(base_ctx);
            return nonce;
        }
    }

    EVP_MD_CTX_free(working_ctx);   // Should be unreachable
    EVP_MD_CTX_free(base_ctx);
    return 0; 
}

void pin_to_core(int core) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
    sched_setaffinity(0, sizeof(set), &set);
}

std::string format_hashrate(double h) {
    if (h >= 1e6) {
        return std::format("{:.2f} MH/s", h / 1e6);
    } if (h >= 1e3) {
        return std::format("{:.2f} kH/s", h / 1e3);
    } return std::format("{:.2f} H/s", h);
}

std::string format_diff(ull d) {
    if (d >= 1e9) {
        return std::format("{:.2f}G", d / 1e9);
    } if (d >= 1e6) {
        return std::format("{:.2f}M", d / 1e6);
    } if (d >= 1e3) {
        return std::format("{:.2f}k", d / 1e3);
    } return std::format("{}", d);
}

void worker(int core,
            std::string region) {
    pin_to_core(core);
    std::string pref = std::format("[cpu{}] ", core);

    int soc = socket(AF_INET, SOCK_STREAM, 0);
    
    if (!util::soc_connect(soc, (struct sockaddr*)&pool, sizeof(pool))) {
        pretty_error("Failed to connect to pool.", pref);
        return;
    } pretty_print("Connected to selected pool.", pref);

    std::string pool_version = util::soc_recv(soc, 100);
    util::strip(pool_version);
    if (core == threads - 1) {
        pretty_print(std::format("Pool version: v{}\n - Region: {}", pool_version, region));
    }

    while (running) {
        util::soc_send(soc, std::format("JOB,{},{},{}", username, difficulty, mining_key));
        std::string job = util::soc_recv(soc, 1024);
        util::strip(job);
        std::vector<std::string> job_info = util::split(job, ',');

        std::string base_string    = job_info[0];
        std::string expected_hash  = job_info[1];
                ull job_difficulty = stoull(job_info[2]);

        auto start = std::chrono::high_resolution_clock::now();
        ull nonce = fast_hash(base_string, expected_hash, job_difficulty);        
        
        if (!running) {
            break;
        } auto end = std::chrono::high_resolution_clock::now();

        double seconds = std::chrono::duration<double>(end - start).count();
        double hash_rate = (double)nonce / seconds;
        util::soc_send(soc, std::format("{},{},PC Miner,{},,cpu{}", nonce, hash_rate, identifier, core));
        std::string feedback = util::soc_recv(soc, 1024);
        util::strip(feedback);

        std::string text;
        ++total_shares;
        if (feedback == "GOOD") {
            ++accepted_shares;
            text = std::format("{}Accepted{} =)", fore::green, fore::white);
        } else {
            ++rejected_shares;
            text = std::format("{}Rejected{} =(", fore::red, fore::white);

        } pretty_print(std::format("({}{}{}/{}{}{}/{}) {} (time {}, difficulty {}, hash rate {}).",
                                   fore::green,
                                   accepted_shares,
                                   fore::white,
                                   fore::red,
                                   rejected_shares,
                                   fore::white,
                                   total_shares,
                                   text, std::format("{:.2f}s", seconds),
                                   format_diff(job_difficulty),
                                   format_hashrate(hash_rate)), pref);
    } close(soc);
    return;
}

int main() {
    std::signal(SIGINT, handle_sigint);

    /* Config file format (config.json):
    {
        "username": "*Username*",
        "mining_key": "*Mining key*",
        "difficulty": "*LOW, MEDIUM or HIGH*",
        "identifier": "*Identifier*",
        "threads": *Threads, recommended $(nproc)*
    }
    */

    pretty_print("Reading configuration...");
    std::ifstream f("config.json");
    if (!f.is_open()) {
        pretty_error("Config file not found. Please create one (config.json).");
        return 1;
    } try {
        Json config = Json::parse(f);
        username   = config["username"];
        mining_key = config["mining_key"];
        difficulty = config["difficulty"];
        identifier = config["identifier"];
        threads    = config["threads"];
    } catch (const Json::exception& e) {
        pretty_error(std::format("Config file is corrupted: {}.", e.what()));
        return 1;
    }

    pretty_print("Getting pool...");
    Response pool_response = cpr::Get(cpr::Url("https://server.duinocoin.com/getPool"));
    if (pool_response.error) {
        pretty_error(std::format("Failed to get pool: [{}] {}",
                                 static_cast<int>(pool_response.error.code),
                                 pool_response.error.message));
        return 1;
    }

    Json pool_info = Json::parse(pool_response.text);

    std::string pool_ip     = pool_info["ip"];
    std::string pool_name   = pool_info["name"];
            int pool_port   = pool_info["port"];
    std::string pool_server = pool_info["server"];
    std::string pool_region = pool_info["region"];

    pretty_print(std::format("Selecting pool {}:{} ({}:{}).", pool_name, pool_server, pool_ip, pool_port));
    // std::this_thread::sleep_for(std::chrono::seconds(10));
    pretty_print(std::format("Mining started at {}.", util::get_datetime()));
    pool.sin_family = AF_INET;
    inet_pton(AF_INET, pool_ip.c_str(), &pool.sin_addr);
    pool.sin_port = htons(pool_port);

    timeout.tv_sec  = 10;
    timeout.tv_usec = 0;

    std::vector<std::thread> workers;
    for (int i = 0; i < threads; ++i) {
        workers.emplace_back(worker, i, pool_region);
    } for (auto& w : workers) {
        w.join();
    }

    return 0;
}
