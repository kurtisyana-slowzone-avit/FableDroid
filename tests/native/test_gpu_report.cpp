// Synthetic standalone test; no game, GPU or Vulkan SDK.
// Checks the gpu_report.json encoder: string escaping (quotes, backslashes,
// every control character, non-ASCII, ill-formed UTF-8, empty and very long
// strings), key ordering, the failure object, host path scrubbing and the
// atomic file replacement.
#include <rex/ui/vulkan/gpu_report.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace gr = rex::ui::vulkan::gpu_report;
namespace fs = std::filesystem;

namespace {

int failures = 0;

#define CHECK(condition)                                                           \
  do {                                                                             \
    if (!(condition)) {                                                            \
      std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #condition "\n"; \
      ++failures;                                                                  \
    }                                                                              \
  } while (0)

// ---------------------------------------------------------------------------
// A small strict JSON parser (RFC 8259) used to check the encoder's output. It
// rejects raw control characters and ill-formed UTF-8 in strings, decodes
// escapes (including surrogate pairs), and keeps object keys in order.

struct Value {
  enum class Type { kNull, kBool, kNumber, kString, kArray, kObject } type = Type::kNull;
  bool boolean = false;
  std::string number;  // As written, to compare integers exactly.
  std::string string;
  std::vector<Value> items;
  // Object member names, parallel to `values`. A vector of pairs would need
  // Value to be complete here.
  std::vector<std::string> keys;
  std::vector<Value> values;

  const Value* Get(std::string_view key) const {
    for (size_t i = 0; i < keys.size(); ++i) {
      if (keys[i] == key) {
        return &values[i];
      }
    }
    return nullptr;
  }
};

// Returns the length of the well-formed UTF-8 sequence at `s[i]`, or 0.
size_t Utf8SequenceLength(std::string_view s, size_t i) {
  const auto b = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
  const unsigned char c = b(i);
  if (c < 0x80) return 1;
  size_t length;
  unsigned char low = 0x80, high = 0xBF;
  if (c >= 0xC2 && c <= 0xDF) {
    length = 2;
  } else if (c >= 0xE0 && c <= 0xEF) {
    length = 3;
    if (c == 0xE0) low = 0xA0;
    if (c == 0xED) high = 0x9F;
  } else if (c >= 0xF0 && c <= 0xF4) {
    length = 4;
    if (c == 0xF0) low = 0x90;
    if (c == 0xF4) high = 0x8F;
  } else {
    return 0;
  }
  if (i + length > s.size()) return 0;
  if (b(i + 1) < low || b(i + 1) > high) return 0;
  for (size_t k = 2; k < length; ++k) {
    if (b(i + k) < 0x80 || b(i + k) > 0xBF) return 0;
  }
  return length;
}

bool IsValidUtf8(std::string_view s) {
  for (size_t i = 0; i < s.size();) {
    size_t length = Utf8SequenceLength(s, i);
    if (!length) return false;
    i += length;
  }
  return true;
}

void AppendUtf8(std::string& out, uint32_t cp) {
  if (cp < 0x80) {
    out += char(cp);
  } else if (cp < 0x800) {
    out += char(0xC0 | (cp >> 6));
    out += char(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += char(0xE0 | (cp >> 12));
    out += char(0x80 | ((cp >> 6) & 0x3F));
    out += char(0x80 | (cp & 0x3F));
  } else {
    out += char(0xF0 | (cp >> 18));
    out += char(0x80 | ((cp >> 12) & 0x3F));
    out += char(0x80 | ((cp >> 6) & 0x3F));
    out += char(0x80 | (cp & 0x3F));
  }
}

class Parser {
 public:
  explicit Parser(std::string_view text) : text_(text) {}

  std::optional<Value> ParseDocument() {
    Value value;
    SkipSpace();
    if (!ParseValue(value, 0)) return std::nullopt;
    SkipSpace();
    if (pos_ != text_.size()) return std::nullopt;
    return value;
  }

 private:
  void SkipSpace() {
    while (pos_ < text_.size() && (text_[pos_] == ' ' || text_[pos_] == '\t' ||
                                   text_[pos_] == '\n' || text_[pos_] == '\r')) {
      ++pos_;
    }
  }

  bool Consume(std::string_view literal) {
    if (text_.substr(pos_, literal.size()) != literal) return false;
    pos_ += literal.size();
    return true;
  }

  bool ParseHex4(uint32_t& out) {
    if (pos_ + 4 > text_.size()) return false;
    out = 0;
    for (int k = 0; k < 4; ++k) {
      char c = text_[pos_++];
      out <<= 4;
      if (c >= '0' && c <= '9') out |= uint32_t(c - '0');
      else if (c >= 'a' && c <= 'f') out |= uint32_t(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') out |= uint32_t(c - 'A' + 10);
      else return false;
    }
    return true;
  }

  bool ParseString(std::string& out) {
    if (!Consume("\"")) return false;
    out.clear();
    while (pos_ < text_.size()) {
      const unsigned char c = static_cast<unsigned char>(text_[pos_]);
      if (c == '"') {
        ++pos_;
        return true;
      }
      if (c < 0x20) return false;  // Raw control characters aren't allowed.
      if (c == '\\') {
        ++pos_;
        if (pos_ >= text_.size()) return false;
        char e = text_[pos_++];
        switch (e) {
          case '"': out += '"'; break;
          case '\\': out += '\\'; break;
          case '/': out += '/'; break;
          case 'b': out += '\b'; break;
          case 'f': out += '\f'; break;
          case 'n': out += '\n'; break;
          case 'r': out += '\r'; break;
          case 't': out += '\t'; break;
          case 'u': {
            uint32_t cp;
            if (!ParseHex4(cp)) return false;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
              uint32_t low;
              if (!Consume("\\u") || !ParseHex4(low) || low < 0xDC00 || low > 0xDFFF) {
                return false;
              }
              cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
              return false;  // Lone low surrogate.
            }
            AppendUtf8(out, cp);
          } break;
          default:
            return false;
        }
        continue;
      }
      size_t length = Utf8SequenceLength(text_, pos_);
      if (!length) return false;
      out.append(text_.substr(pos_, length));
      pos_ += length;
    }
    return false;
  }

  bool ParseNumber(std::string& out) {
    size_t start = pos_;
    if (pos_ < text_.size() && text_[pos_] == '-') ++pos_;
    if (pos_ >= text_.size()) return false;
    if (text_[pos_] == '0') {
      ++pos_;
    } else if (text_[pos_] >= '1' && text_[pos_] <= '9') {
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    } else {
      return false;
    }
    if (pos_ < text_.size() && text_[pos_] == '.') {
      ++pos_;
      size_t digits = pos_;
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
      if (pos_ == digits) return false;
    }
    if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
      size_t digits = pos_;
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
      if (pos_ == digits) return false;
    }
    out.assign(text_.substr(start, pos_ - start));
    return true;
  }

  bool ParseValue(Value& value, int depth) {
    if (depth > 64 || pos_ >= text_.size()) return false;
    char c = text_[pos_];
    if (c == '{') {
      ++pos_;
      value.type = Value::Type::kObject;
      SkipSpace();
      if (Consume("}")) return true;
      for (;;) {
        SkipSpace();
        std::string key;
        if (!ParseString(key)) return false;
        for (const std::string& existing : value.keys) {
          if (existing == key) return false;  // Duplicate key.
        }
        SkipSpace();
        if (!Consume(":")) return false;
        SkipSpace();
        Value child;
        if (!ParseValue(child, depth + 1)) return false;
        value.keys.push_back(std::move(key));
        value.values.push_back(std::move(child));
        SkipSpace();
        if (Consume("}")) return true;
        if (!Consume(",")) return false;
      }
    }
    if (c == '[') {
      ++pos_;
      value.type = Value::Type::kArray;
      SkipSpace();
      if (Consume("]")) return true;
      for (;;) {
        SkipSpace();
        Value child;
        if (!ParseValue(child, depth + 1)) return false;
        value.items.push_back(std::move(child));
        SkipSpace();
        if (Consume("]")) return true;
        if (!Consume(",")) return false;
      }
    }
    if (c == '"') {
      value.type = Value::Type::kString;
      return ParseString(value.string);
    }
    if (Consume("true")) {
      value.type = Value::Type::kBool;
      value.boolean = true;
      return true;
    }
    if (Consume("false")) {
      value.type = Value::Type::kBool;
      return true;
    }
    if (Consume("null")) {
      value.type = Value::Type::kNull;
      return true;
    }
    value.type = Value::Type::kNumber;
    return ParseNumber(value.number);
  }

  std::string_view text_;
  size_t pos_ = 0;
};

std::optional<Value> Parse(std::string_view text) { return Parser(text).ParseDocument(); }

// Encodes `s` as a JSON string, parses it back and returns the decoded value.
std::optional<std::string> RoundTrip(std::string_view s) {
  std::string json;
  gr::AppendJsonString(json, s);
  if (!IsValidUtf8(json)) return std::nullopt;
  Value value;
  auto parsed = Parse(json);
  if (!parsed || parsed->type != Value::Type::kString) return std::nullopt;
  return parsed->string;
}

std::string Encode(std::string_view s) {
  std::string json;
  gr::AppendJsonString(json, s);
  return json;
}

const std::string kReplacement = "\xEF\xBF\xBD";  // U+FFFD

std::string ReadFile(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

void WriteFile(const fs::path& path, std::string_view contents) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file << contents;
}

// ---------------------------------------------------------------------------

void TestQuotesAndBackslashes() {
  CHECK(Encode("a\"b\\c") == "\"a\\\"b\\\\c\"");
  CHECK(Encode("\\\"") == "\"\\\\\\\"\"");
  CHECK(Encode("C:\\path") == "\"C:\\\\path\"");
  CHECK(RoundTrip("\"\"\\\\\"") == "\"\"\\\\\"");
  CHECK(Encode("/") == "\"/\"");
}

void TestEveryControlCharacter() {
  const std::map<int, std::string> short_escapes = {
      {'\b', "\\b"}, {'\f', "\\f"}, {'\n', "\\n"}, {'\r', "\\r"}, {'\t', "\\t"}};
  for (int c = 0; c < 0x20; ++c) {
    const std::string s(1, char(c));
    const std::string json = Encode(s);
    auto it = short_escapes.find(c);
    if (it != short_escapes.end()) {
      CHECK(json == "\"" + it->second + "\"");
    } else {
      static constexpr char kHex[] = "0123456789abcdef";
      CHECK(json == std::string("\"\\u00") + kHex[c >> 4] + kHex[c & 0xF] + "\"");
    }
    CHECK(RoundTrip(s) == s);
    // Embedded among other text, too.
    const std::string embedded = "x" + s + "y" + s;
    CHECK(RoundTrip(embedded) == embedded);
  }
  // DEL isn't a JSON control character, but it's escaped so the file stays
  // readable as text.
  CHECK(Encode("\x7F") == "\"\\u007f\"");
  CHECK(RoundTrip("\x7F") == "\x7F");
  // An embedded NUL doesn't end the string.
  const std::string with_nul("a\0b", 3);
  CHECK(Encode(with_nul) == "\"a\\u0000b\"");
  CHECK(RoundTrip(with_nul) == with_nul);
}

void TestNonAscii() {
  // Two-, three- and four-byte sequences, and the code space boundaries.
  const std::string samples[] = {
      "Gr\xC3\xB6\xC3\x9F" "e",              // "Grosse" with o-umlaut and sharp s
      "\xE6\x97\xA5\xE6\x9C\xAC",            // U+65E5 U+672C
      "\xF0\x9F\x98\x80",                    // U+1F600
      "\xC2\x80",                            // U+0080
      "\xDF\xBF",                            // U+07FF
      "\xE0\xA0\x80",                        // U+0800
      "\xED\x9F\xBF",                        // U+D7FF
      "\xEE\x80\x80",                        // U+E000
      "\xEF\xBF\xBF",                        // U+FFFF
      "\xF0\x90\x80\x80",                    // U+10000
      "\xF4\x8F\xBF\xBF",                    // U+10FFFF
      "\xE2\x80\xA8\xE2\x80\xA9",            // U+2028, U+2029
      "Adreno (TM) 750 \xE2\x84\xA2",        // U+2122
  };
  for (const std::string& s : samples) {
    CHECK(Encode(s) == "\"" + s + "\"");  // Copied unchanged.
    CHECK(RoundTrip(s) == s);
  }
}

void TestInvalidUtf8() {
  struct Case {
    std::string input;
    std::string expected;
  };
  const std::string R = kReplacement;
  const Case cases[] = {
      {"\x80", R},                                  // Lone continuation byte.
      {"\xBF", R},
      {"\xFF", R},                                  // Never valid.
      {"\xFE", R},
      {"\xC0\xAF", R + R},                          // Overlong '/'.
      {"\xC1\xBF", R + R},                          // Overlong.
      {"\xE0\x80\xAF", R + R + R},                  // Overlong three-byte.
      {"\xF0\x80\x80\xAF", R + R + R + R},          // Overlong four-byte.
      {"\xED\xA0\x80", R + R + R},                  // UTF-16 surrogate D800.
      {"\xED\xBF\xBF", R + R + R},                  // Surrogate DFFF.
      {"\xF4\x90\x80\x80", R + R + R + R},          // Above U+10FFFF.
      {"\xF5\x80\x80\x80", R + R + R + R},
      {"\xE2\x82", R},                              // Truncated at the end.
      {"\xE2\x82" "A", R + "A"},                    // Truncated before ASCII.
      {"\xF0\x9F\x98", R},                          // Truncated four-byte.
      {"\xF0\x9F\x98" "\xF0\x9F\x98\x80", R + "\xF0\x9F\x98\x80"},
      {"a\xC3", "a" + R},
      {"\xC3\x28", R + "("},
      {"ok\x80\"\\\n", "ok" + R + "\"\\\n"},      // Mixed with escapes.
  };
  for (const Case& c : cases) {
    const std::string json = Encode(c.input);
    CHECK(IsValidUtf8(json));
    auto decoded = RoundTrip(c.input);
    CHECK(decoded.has_value());
    if (decoded && *decoded != c.expected) {
      std::cerr << "  ill-formed input of " << c.input.size() << " bytes decoded to "
                << decoded->size() << " bytes, expected " << c.expected.size() << "\n";
      ++failures;
    }
  }
  // Every single byte and every two-byte combination gives valid JSON.
  for (int a = 0; a < 256; ++a) {
    for (int b = 0; b < 256; ++b) {
      const std::string s = {char(a), char(b)};
      const std::string json = Encode(s);
      if (!IsValidUtf8(json) || !Parse(json)) {
        std::cerr << "  bytes " << a << ", " << b << " gave invalid JSON\n";
        ++failures;
        return;
      }
    }
  }
}

void TestEmptyValues() {
  CHECK(Encode("") == "\"\"");
  CHECK(RoundTrip("") == "");

  gr::Document empty;
  CHECK(empty.ToJson() == "{}\n");
  CHECK(!empty.HasFailure());

  gr::Document doc;
  doc.SetString("empty", "");
  doc.SetEmptyArray("list");
  doc.AppendObjectToArray("objects");
  doc.SetNull("missing");
  // Empty paths and empty segments are ignored.
  doc.SetString("", "x");
  doc.SetString("a..b", "x");
  doc.SetString(".a", "x");
  doc.SetString("a.", "x");
  doc.AppendToArray("", "x");
  doc.Remove("");
  doc.Remove("does.not.exist");
  auto parsed = Parse(doc.ToJson());
  CHECK(parsed && parsed->type == Value::Type::kObject);
  if (!parsed) return;
  CHECK(parsed->keys.size() == 4);
  const Value* e = parsed->Get("empty");
  CHECK(e && e->type == Value::Type::kString && e->string.empty());
  const Value* list = parsed->Get("list");
  CHECK(list && list->type == Value::Type::kArray && list->items.empty());
  const Value* objects = parsed->Get("objects");
  CHECK(objects && objects->items.size() == 1 &&
        objects->items[0].type == Value::Type::kObject && objects->items[0].keys.empty());
  const Value* missing = parsed->Get("missing");
  CHECK(missing && missing->type == Value::Type::kNull);
}

void TestVeryLongStrings() {
  // 4 MiB of pseudo-random bytes, valid and invalid, with every control
  // character.
  std::mt19937 rng(12345);
  std::string s;
  s.reserve(4 << 20);
  while (s.size() < (4u << 20)) {
    switch (rng() % 4) {
      case 0: s += char(rng() % 0x20); break;
      case 1: s += "\xE6\x97\xA5\"\\"; break;
      case 2: s += char(rng() & 0xFF); break;
      default: s += "Adreno"; break;
    }
  }
  const std::string json = Encode(s);
  CHECK(IsValidUtf8(json));
  auto decoded = RoundTrip(s);
  CHECK(decoded.has_value());
  if (decoded) {
    CHECK(IsValidUtf8(*decoded));
    CHECK(decoded->size() >= s.size() / 2);
  }
  // A long valid string round-trips exactly, in a document too.
  std::string valid;
  while (valid.size() < (1u << 20)) valid += "ab\"c\\\n\x01\xC3\xB6\xF0\x9F\x98\x80";
  CHECK(RoundTrip(valid) == valid);
  gr::Document doc;
  doc.SetString("long", valid);
  doc.SetString(std::string(10000, 'k'), "long key");
  auto parsed = Parse(doc.ToJson());
  CHECK(parsed && parsed->Get("long") && parsed->Get("long")->string == valid);
  CHECK(parsed && parsed->Get(std::string(10000, 'k')));
}

void TestOrderingAndTypes() {
  gr::Document doc;
  doc.SetString("c", "first");
  doc.SetInteger("a", 1);
  doc.SetString("b.inner.z", "z");
  doc.SetString("b.inner.y", "y");
  doc.SetInteger("a", 2);  // Replaced in place.
  doc.SetBool("t", true);
  doc.SetBool("f", false);
  doc.SetInteger("min", std::numeric_limits<int64_t>::min());
  doc.SetUnsigned("max", std::numeric_limits<uint64_t>::max());
  doc.SetDouble("half", 0.5);
  doc.SetDouble("sixteen", 16.0);
  doc.SetDouble("nan", std::numeric_limits<double>::quiet_NaN());
  doc.SetDouble("inf", std::numeric_limits<double>::infinity());
  doc.SetNumber("u32", uint32_t(4294967295u));
  doc.SetNumber("i32", int32_t(-7));
  doc.SetNumber("f32", 16.0f);
  doc.SetEnum("mode", 2, "Fifo");
  doc.AppendToArray("list", "one");
  doc.AppendToArray("list", "two\n");
  size_t i0 = doc.AppendObjectToArray("heaps");
  size_t i1 = doc.AppendObjectToArray("heaps");
  CHECK(i0 == 0 && i1 == 1);
  doc.SetUnsigned("heaps.1.size", 42);
  doc.SetUnsigned("heaps.0.size", 7);
  doc.SetString("heaps.5.size", "out of range is ignored");
  doc.SetString("c.d", "a string replaced by an object");
  doc.SetString("removed.x", "x");
  doc.Remove("removed");
  doc.SetString("b.inner.z", "z2");

  const std::string json = doc.ToJson();
  auto parsed = Parse(json);
  CHECK(parsed.has_value());
  if (!parsed) {
    std::cerr << json;
    return;
  }
  const std::vector<std::string>& keys = parsed->keys;
  const std::vector<std::string> expected_keys = {"c", "a", "b", "t", "f", "min", "max",
                                                  "half", "sixteen", "nan", "inf", "u32",
                                                  "i32", "f32", "mode", "list", "heaps"};
  CHECK(keys == expected_keys);
  CHECK(parsed->Get("a")->number == "2");
  const Value* inner = parsed->Get("b")->Get("inner");
  CHECK(inner && inner->keys.size() == 2 && inner->keys[0] == "z" &&
        inner->values[0].string == "z2" && inner->keys[1] == "y");
  CHECK(parsed->Get("c")->type == Value::Type::kObject);
  CHECK(parsed->Get("c")->Get("d")->string == "a string replaced by an object");
  CHECK(parsed->Get("t")->boolean && !parsed->Get("f")->boolean);
  CHECK(parsed->Get("min")->number == "-9223372036854775808");
  CHECK(parsed->Get("max")->number == "18446744073709551615");
  CHECK(std::stod(parsed->Get("half")->number) == 0.5);
  CHECK(std::stod(parsed->Get("sixteen")->number) == 16.0);
  CHECK(parsed->Get("nan")->type == Value::Type::kNull);
  CHECK(parsed->Get("inf")->type == Value::Type::kNull);
  CHECK(parsed->Get("u32")->number == "4294967295");
  CHECK(parsed->Get("i32")->number == "-7");
  CHECK(std::stod(parsed->Get("f32")->number) == 16.0);
  CHECK(parsed->Get("mode")->Get("value")->number == "2");
  CHECK(parsed->Get("mode")->Get("name")->string == "Fifo");
  const Value* list = parsed->Get("list");
  CHECK(list->items.size() == 2 && list->items[0].string == "one" &&
        list->items[1].string == "two\n");
  const Value* heaps = parsed->Get("heaps");
  CHECK(heaps->items.size() == 2 && heaps->items[0].Get("size")->number == "7" &&
        heaps->items[1].Get("size")->number == "42");
  CHECK(json.back() == '\n');
}

void TestFailureObject() {
  gr::Document doc;
  doc.SetString("vulkan.loader", "system");
  CHECK(!doc.HasFailure());
  doc.SetFailure("instance", -9, "ErrorIncompatibleDriver", "vkCreateInstance \"failed\"");
  CHECK(doc.HasFailure());
  auto parsed = Parse(doc.ToJson());
  CHECK(parsed.has_value());
  if (!parsed) return;
  const Value* failure = parsed->Get("failure");
  CHECK(failure && failure->type == Value::Type::kObject);
  if (!failure) return;
  CHECK(failure->keys.size() == 3);
  CHECK(failure->Get("stage")->string == "instance");
  CHECK(failure->Get("vk_result")->Get("value")->number == "-9");
  CHECK(failure->Get("vk_result")->Get("name")->string == "ErrorIncompatibleDriver");
  CHECK(failure->Get("detail")->string == "vkCreateInstance \"failed\"");

  // A later failure replaces the earlier one, and a failure without a
  // VkResult records null.
  doc.SetFailure("device", "Vulkan device doesn't support independentBlend");
  parsed = Parse(doc.ToJson());
  CHECK(parsed && parsed->Get("failure")->Get("stage")->string == "device");
  CHECK(parsed && parsed->Get("failure")->Get("vk_result")->type == Value::Type::kNull);

  doc.ClearFailure();
  CHECK(!doc.HasFailure());
  parsed = Parse(doc.ToJson());
  CHECK(parsed && !parsed->Get("failure") && parsed->Get("vulkan"));
}

void TestScrubHostPaths() {
  CHECK(gr::ScrubHostPaths("Driver Path: /vendor/lib64/hw/vulkan.adreno.so") ==
        "Driver Path: <path>");
  CHECK(gr::ScrubHostPaths("/data/user/0/com.example/files/gpu_drivers") == "<path>");
  CHECK(gr::ScrubHostPaths("lib='/sdcard/Android/data/x/files/a.so', ok") ==
        "lib='<path>', ok");
  CHECK(gr::ScrubHostPaths("C:\\Users\\someone\\driver.dll") == "<path>");
  CHECK(gr::ScrubHostPaths("(d:/work/mesa)") == "(<path>)");
  CHECK(gr::ScrubHostPaths("cache ~/.cache/mesa") == "cache <path>");
  CHECK(gr::ScrubHostPaths("x\n/vendor/a\ny") == "x\n<path>\ny");
  // A label without a space before the path.
  CHECK(gr::ScrubHostPaths("Driver Path:/vendor/lib64/hw/vulkan.adreno.so") ==
        "Driver Path:<path>");
  CHECK(gr::ScrubHostPaths("cache:/data/user/0/com.example/cache") == "cache:<path>");
  CHECK(gr::ScrubHostPaths("dir=~/x") == "dir=<path>");
  CHECK(gr::ScrubHostPaths("lib:C:\\drivers\\a.dll") == "lib:<path>");
  // File URLs are paths too.
  CHECK(gr::ScrubHostPaths("see file:///data/local/tmp/a.so") == "see <path>");
  CHECK(gr::ScrubHostPaths("FILE://localhost/etc/x") == "<path>");
  // Not paths: dates, fractions, version strings and plain names.
  CHECK(gr::ScrubHostPaths("Date: 07/26/23") == "Date: 07/26/23");
  CHECK(gr::ScrubHostPaths("Mesa 25.0.0-devel (git-5f3a2b1c)") ==
        "Mesa 25.0.0-devel (git-5f3a2b1c)");
  CHECK(gr::ScrubHostPaths("Compiler Version: E031.45.02.16") ==
        "Compiler Version: E031.45.02.16");
  CHECK(gr::ScrubHostPaths("a / b") == "a / b");
  // Web URLs and ratios aren't host paths.
  CHECK(gr::ScrubHostPaths("https://docs.mesa3d.org/drivers") ==
        "https://docs.mesa3d.org/drivers");
  CHECK(gr::ScrubHostPaths("ratio 3:2/4") == "ratio 3:2/4");
  CHECK(gr::ScrubHostPaths("Adreno (TM) 750") == "Adreno (TM) 750");
  CHECK(gr::ScrubHostPaths("") == "");
  CHECK(gr::ScrubHostPaths("turnip27") == "turnip27");
}

void TestFormatVulkanVersion() {
  CHECK(gr::FormatVulkanVersion((1u << 22) | (3u << 12) | 278u) == "1.3.278");
  CHECK(gr::FormatVulkanVersion(1u << 22) == "1.0.0");
  CHECK(gr::FormatVulkanVersion(0) == "0.0.0");
  // The variant bits are ignored.
  CHECK(gr::FormatVulkanVersion((7u << 29) | (127u << 22) | (1023u << 12) | 4095u) ==
        "127.1023.4095");
}

void TestAtomicReplace(const fs::path& dir) {
  const fs::path report = dir / "gpu_report.json";
  const fs::path temp = dir / "gpu_report.json.tmp";
  WriteFile(report, "old report");
  WriteFile(temp, "stale temporary file from a killed process");
  CHECK(gr::WriteFileAtomically(report, "{\"new\": true}\n"));
  CHECK(ReadFile(report) == "{\"new\": true}\n");
  CHECK(!fs::exists(temp));
  // Shorter contents replace the file rather than overwrite its start.
  CHECK(gr::WriteFileAtomically(report, "{}\n"));
  CHECK(ReadFile(report) == "{}\n");
  // Bytes are written unchanged (no newline translation on Windows).
  CHECK(gr::WriteFileAtomically(report, std::string("a\r\nb\n\0c", 7)));
  CHECK(ReadFile(report) == std::string("a\r\nb\n\0c", 7));
  // A missing directory fails without throwing or creating anything.
  const fs::path missing = dir / "missing" / "gpu_report.json";
  CHECK(!gr::WriteFileAtomically(missing, "{}"));
  CHECK(!fs::exists(dir / "missing"));
  // If the temporary file can't be created, the old report stays.
  fs::create_directory(dir / "blocked");
  fs::create_directory(dir / "blocked" / "gpu_report.json.tmp");
  WriteFile(dir / "blocked" / "gpu_report.json", "kept");
  CHECK(!gr::WriteFileAtomically(dir / "blocked" / "gpu_report.json", "{}"));
  CHECK(ReadFile(dir / "blocked" / "gpu_report.json") == "kept");
}

void SetStorageEnvironment(const fs::path& dir) {
  const std::string value = dir.string();
#ifdef _WIN32
  _putenv_s("REX_ANDROID_STORAGE_DIR", value.c_str());
#else
  setenv("REX_ANDROID_STORAGE_DIR", value.c_str(), 1);
#endif
}

void TestProcessWideReport(const fs::path& dir) {
  // Must run before anything else uses the process-wide report.
  SetStorageEnvironment(dir);
  CHECK(gr::IsEnabled());
  CHECK(!gr::IsComplete());
  const fs::path report = dir / "gpu_report.json";

  gr::SetString("vulkan.loader", "system");
  gr::SetNumber("vulkan.device.vendor_id", uint32_t(0x5143));
  gr::SetBool("vulkan.device.features.geometryShader.supported", true);
  gr::AppendToArray("vulkan.device.extensions.enabled", "VK_KHR_swapchain");
  gr::SetEnum("vulkan.swapchain.present_mode", 1, "Mailbox");
  CHECK(gr::ReportFailure("swapchain", -1000001004, "ErrorOutOfDateKHR", "vkCreateSwapchainKHR"));
  CHECK(!gr::IsComplete());
  auto parsed = Parse(ReadFile(report));
  CHECK(parsed.has_value());
  if (!parsed) return;
  CHECK(parsed->keys.size() >= 2 && parsed->keys[0] == "schema_version" &&
        parsed->values[0].number == std::to_string(gr::kSchemaVersion));
  CHECK(parsed->Get("failure") &&
        parsed->Get("failure")->Get("stage")->string == "swapchain" &&
        parsed->Get("failure")->Get("vk_result")->Get("value")->number == "-1000001004");
  CHECK(parsed->Get("vulkan")->Get("device")->Get("vendor_id")->number == "20803");
  CHECK(!fs::exists(dir / "gpu_report.json.tmp"));

  // A successful start-up removes the failure and replaces the file.
  CHECK(gr::FlushComplete());
  CHECK(gr::IsComplete());
  parsed = Parse(ReadFile(report));
  CHECK(parsed && !parsed->Get("failure") &&
        parsed->Get("vulkan")->Get("swapchain")->Get("present_mode")->Get("name")->string ==
            "Mailbox");

  // A later failure is reported again.
  gr::SetFailure("device", "lost");
  CHECK(!gr::IsComplete());
  CHECK(gr::Flush());
  parsed = Parse(ReadFile(report));
  CHECK(parsed && parsed->Get("failure") &&
        parsed->Get("failure")->Get("vk_result")->type == Value::Type::kNull);
  CHECK(gr::ToJson() == ReadFile(report));
}

}  // namespace

int main() {
  const fs::path dir =
      fs::temp_directory_path() / ("rex_gpu_report_test_" + std::to_string(std::random_device{}()));
  fs::remove_all(dir);
  fs::create_directories(dir / "atomic");
  fs::create_directories(dir / "process");

  TestProcessWideReport(dir / "process");
  TestQuotesAndBackslashes();
  TestEveryControlCharacter();
  TestNonAscii();
  TestInvalidUtf8();
  TestEmptyValues();
  TestVeryLongStrings();
  TestOrderingAndTypes();
  TestFailureObject();
  TestScrubHostPaths();
  TestFormatVulkanVersion();
  TestAtomicReplace(dir / "atomic");

  std::error_code ec;
  fs::remove_all(dir, ec);
  if (failures) {
    std::cerr << "FAIL: " << failures << " gpu_report check(s) failed\n";
    return 1;
  }
  std::cout << "PASS: JSON escaping, UTF-8 repair, ordering, failure object, path scrubbing "
               "and atomic replace\n";
  return 0;
}
