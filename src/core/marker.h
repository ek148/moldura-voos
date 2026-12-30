// Procura uma marca num ficheiro que chega aos bocados. A primeira letra só pode aparecer no início da marca.
#pragma once
#include <cstddef>
#include <cstdint>

class MarkerFinder {
 public:
  explicit MarkerFinder(const char *m) : mark(m) {}
  void feed(const uint8_t *d, size_t n) {
    for (size_t i = 0; i < n && !found; i++) {
      char c = char(d[i]);
      at = c == mark[at] ? at + 1 : c == mark[0] ? 1 : 0;
      found = !mark[at];
    }
  }
  bool found = false;

 private:
  const char *mark;
  size_t at = 0;
};
