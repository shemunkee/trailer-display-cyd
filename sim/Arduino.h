// Mac simulator (env:sim): the small part of the Arduino core the shared UI and data code uses.
// Not for the boards. See sim/README.md.
#pragma once

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <string>

uint32_t millis();
void delay(uint32_t ms);

template <typename T, typename L, typename H>
inline T constrain(T v, L lo, H hi) {
  return v < lo ? (T)lo : (v > hi ? (T)hi : v);
}

// Arduino's min and max take mixed types (e.g. int and uint8_t)
template <typename A, typename B>
inline auto min(A a, B b) -> decltype(a < b ? a : b) { return b < a ? b : a; }
template <typename A, typename B>
inline auto max(A a, B b) -> decltype(a < b ? a : b) { return a < b ? b : a; }

// Arduino's String, backed by std::string
class String {
 public:
  String() = default;
  String(const char* s) : s_(s ? s : "") {}
  String(const std::string& s) : s_(s) {}
  String(char c) : s_(1, c) {}
  explicit String(int v) : s_(std::to_string(v)) {}
  explicit String(unsigned v) : s_(std::to_string(v)) {}

  const char* c_str() const { return s_.c_str(); }
  const char* begin() const { return s_.c_str(); }
  const char* end() const { return s_.c_str() + s_.size(); }
  unsigned length() const { return (unsigned)s_.size(); }
  bool isEmpty() const { return s_.empty(); }
  char operator[](unsigned i) const { return i < s_.size() ? s_[i] : 0; }
  char charAt(unsigned i) const { return (*this)[i]; }

  String substring(unsigned from) const { return from >= s_.size() ? String() : String(s_.substr(from)); }
  String substring(unsigned from, unsigned to) const {
    if (from >= s_.size() || to <= from) return String();
    return String(s_.substr(from, to - from));
  }
  int indexOf(char c) const {
    auto p = s_.find(c);
    return p == std::string::npos ? -1 : (int)p;
  }
  int indexOf(const char* t) const {
    auto p = s_.find(t);
    return p == std::string::npos ? -1 : (int)p;
  }
  bool startsWith(const String& p) const { return s_.rfind(p.s_, 0) == 0; }
  bool endsWith(const String& p) const {
    return s_.size() >= p.s_.size() && s_.compare(s_.size() - p.s_.size(), p.s_.size(), p.s_) == 0;
  }
  void replace(char a, char b) { std::replace(s_.begin(), s_.end(), a, b); }
  void replace(const String& a, const String& b) {
    if (a.s_.empty()) return;
    for (size_t p = 0; (p = s_.find(a.s_, p)) != std::string::npos; p += b.s_.size()) s_.replace(p, a.s_.size(), b.s_);
  }
  void toLowerCase() {
    for (auto& c : s_) c = (char)tolower((unsigned char)c);
  }
  void toUpperCase() {
    for (auto& c : s_) c = (char)toupper((unsigned char)c);
  }
  void trim() {
    size_t a = s_.find_first_not_of(" \t\r\n");
    size_t b = s_.find_last_not_of(" \t\r\n");
    s_ = a == std::string::npos ? "" : s_.substr(a, b - a + 1);
  }
  int toInt() const { return atoi(s_.c_str()); }

  String& operator+=(const String& o) { s_ += o.s_; return *this; }
  String& operator+=(const char* o) { s_ += o ? o : ""; return *this; }
  String& operator+=(char c) { s_ += c; return *this; }
  bool operator==(const String& o) const { return s_ == o.s_; }
  bool operator==(const char* o) const { return s_ == (o ? o : ""); }
  bool operator!=(const String& o) const { return s_ != o.s_; }
  bool operator!=(const char* o) const { return !(*this == o); }

  friend String operator+(const String& a, const String& b) { return String(a.s_ + b.s_); }
  friend String operator+(const String& a, const char* b) { return String(a.s_ + (b ? b : "")); }
  friend String operator+(const char* a, const String& b) { return String((a ? a : "") + b.s_); }
  friend String operator+(const String& a, char b) { return String(a.s_ + b); }

 private:
  std::string s_;
};

// Serial goes to the Terminal
struct SimSerial {
  void begin(unsigned long) {}
  template <typename... A>
  int printf(const char* fmt, A... a) { return ::printf(fmt, a...); }
  int printf(const char* s) { return ::printf("%s", s); }
  void print(const char* s) { fputs(s, stdout); }
  void print(const String& s) { fputs(s.c_str(), stdout); }
  void println(const char* s = "") { puts(s); }
  void println(const String& s) { puts(s.c_str()); }
};
extern SimSerial Serial;

struct SimEsp {
  uint64_t getEfuseMac() { return 0x0000534953000000ULL; }  // "SIM" device id
  [[noreturn]] void restart();
};
extern SimEsp ESP;

// FreeRTOS critical sections: the simulator runs everything on one thread
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
