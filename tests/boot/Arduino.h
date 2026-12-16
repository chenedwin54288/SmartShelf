#pragma once
#include <cstdint>
#include <string>

struct TestSerial {
  std::string input;
  std::string output;
  size_t pos = 0;
  bool available() const { return pos < input.size(); }
  char read() { return input[pos++]; }
  void println(const char *message) { output += message; output += '\n'; }
};

extern TestSerial Serial;
uint32_t millis();
void delay(uint32_t ms);
