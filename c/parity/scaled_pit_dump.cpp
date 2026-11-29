// Parity helper (not part of the C build): prints, for each seed, the 7227c05 ScaledPitMaze cells + start/key
// state hash, pit count and pits-as-walls BFS length, in the same format as `test_scaled_pit_maze --dump`.
// Build against the C++ tree: g++ -std=c++17 -O2 -I<src-orig>/include scaled_pit_dump.cpp <sha256.o> -o scaled_pit_dump
#include "pchie/ScaledPitMaze.h"
#include "pchie/Sha256.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    const pchie::MazeGrid g = pchie::ScaledPitMaze::make(std::strtoull(argv[i], nullptr, 10));
    std::vector<uint8_t> b;
    for (int y = 0; y < g.height(); ++y)
      for (int x = 0; x < g.width(); ++x) b.push_back(uint8_t(g.cell(x, y)));
    b.push_back(uint8_t(g.x())); b.push_back(uint8_t(g.y())); b.push_back(uint8_t(g.have_key())); b.push_back(uint8_t(g.door_open()));
    const auto h = pchie::Sha256::hash(b.data(), b.size());
    std::printf("seed %s pits %d avoid %d sha ", argv[i], pchie::ScaledPitMaze::pit_count(g), pchie::MazeOracle::shortest_length_avoiding_pits(g));
    for (uint8_t c : h) std::printf("%02x", c);
    std::printf("\n");
  }
}
