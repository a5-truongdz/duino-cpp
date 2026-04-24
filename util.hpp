/*
`util.hpp` by `Tr43212`.
Single file header.
*/

#pragma once
#include <cerrno>
#include <ctime>
#include <vector>
#include <string>
#include <sstream>
#include <cctype>
#include <chrono>
#include <format>
#include <fcntl.h>

#include <sys/socket.h>

namespace util {
    inline std::vector<std::string> split(const std::string &s, char delim) {
        std::vector<std::string> output;
        std::stringstream ss(s);
        std::string item;
        while (std::getline(ss, item, delim)) {
            output.push_back(item);
        } return output;
    }

    inline bool soc_connect(int fd, struct sockaddr* addr, size_t size) {
        int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);

        int n = connect(fd, addr, size);
        if (n < 0 && errno != EINPROGRESS) {
            return false;
        }

        fd_set fdset;
        FD_ZERO(&fdset);
        FD_SET(fd, &fdset);
        struct timeval timeout(10, 0);

        if (select(fd + 1, nullptr, &fdset, nullptr, &timeout) > 0) {
            int so_error;
            socklen_t len = sizeof(so_error);

            getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len);
            if (so_error == 0) {
                fcntl(fd, F_SETFL, flags);
                return true;
            }
        } return false;
    }

    inline std::string soc_recv(int soc, int n) {
        std::vector<char> buf(n);
        ssize_t b = recv(soc, buf.data(), n, 0);
        return std::string(buf.data(), b);
    }

    inline void soc_send(int soc, const std::string &s) {
        send(soc, s.c_str(), s.size(), 0);
    }

    inline void strip(std::string &s) {
        size_t start = 0;
        size_t end   = s.size();
        while (start < end && std::isspace(static_cast<unsigned char>(s[start]))) {
            ++start;
        } while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
            --end;
        } s.erase(end);
        s.erase(0, start);
    }

    inline std::string get_datetime() {
        auto now = std::chrono::system_clock::now();
        auto now_sec = std::chrono::floor<std::chrono::seconds>(now);
        return std::format("{:%d/%m/%Y - %H:%M:%S}", now_sec);
    }
}
