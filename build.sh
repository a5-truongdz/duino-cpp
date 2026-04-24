#!/bin/sh
set -x

g++ -std=c++20 -O3 -march=native -g -v -lcurl -lcrypto -lcpr -o miner main.cpp
chmod +x miner
