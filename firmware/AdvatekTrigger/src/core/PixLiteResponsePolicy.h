#pragma once

#include "JsonLite.h"

namespace advatek {

inline bool pixLiteJsonGap(const char *body, int16_t start, int16_t end,
                           char separator = '\0') {
  for (int16_t i = start; i < end; ++i) {
    const char c = body[i];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
    if (c != separator) return false;
    separator = '\0';
  }
  return separator == '\0';
}

inline bool pixLiteVersionPrimitive(const char *body, const JsonDocument &doc,
                                    int16_t index) {
  if (doc.equals(index, "true") || doc.equals(index, "false") ||
      doc.equals(index, "null")) return true;
  const auto &token = doc.token(index);
  int16_t cursor = token.start;
  if (cursor < token.end && body[cursor] == '-') ++cursor;
  const auto digits = [&]() {
    const int16_t start = cursor;
    while (cursor < token.end && body[cursor] >= '0' && body[cursor] <= '9') ++cursor;
    return cursor > start;
  };
  if (cursor < token.end && body[cursor] == '0') ++cursor;
  else if (!digits()) return false;
  if (cursor < token.end && body[cursor] == '.') {
    ++cursor;
    if (!digits()) return false;
  }
  if (cursor < token.end && (body[cursor] == 'e' || body[cursor] == 'E')) {
    ++cursor;
    if (cursor < token.end && (body[cursor] == '+' || body[cursor] == '-')) ++cursor;
    if (!digits()) return false;
  }
  return cursor == token.end;
}

inline bool pixLiteVersionString(const char *body, const JsonToken &token) {
  for (int16_t i = token.start; i < token.end; ++i) {
    const auto c = static_cast<unsigned char>(body[i]);
    if (c < 0x20) return false;
    if (c != '\\') continue;
    if (++i >= token.end) return false;
    if (strchr("\"\\/bfnrt", body[i])) continue;
    if (body[i] != 'u' || token.end - i < 5) return false;
    for (int digit = 0; digit < 4; ++digit) {
      if (!strchr("0123456789abcdefABCDEF", body[++i])) return false;
    }
  }
  return true;
}

// JsonLite skips punctuation. Validate the container gaps before trusting
// its key/value and array-item lookups for version negotiation.
inline bool pixLiteVersionJsonShape(const char *body, const JsonDocument &doc,
                                    int16_t length) {
  if (doc.token(0).type != JsonTokenType::Object ||
      !pixLiteJsonGap(body, 0, doc.token(0).start) ||
      !pixLiteJsonGap(body, doc.token(0).end, length)) return false;
  for (int16_t index = 0; index < doc.count(); ++index) {
    const auto &container = doc.token(index);
    if (container.type == JsonTokenType::Primitive &&
        !pixLiteVersionPrimitive(body, doc, index)) return false;
    if (container.type == JsonTokenType::String &&
        !pixLiteVersionString(body, container)) return false;
    const bool object = container.type == JsonTokenType::Object;
    if (!object && container.type != JsonTokenType::Array) continue;
    int16_t cursor = container.start + 1;
    int children = 0;
    for (int16_t child = index + 1; child < doc.count() &&
         doc.token(child).parent == index; child = doc.skip(child)) {
      const auto &token = doc.token(child);
      const bool string = token.type == JsonTokenType::String;
      const bool value = object && children % 2 != 0;
      if (object && !value && !string) return false;
      // The controller emits literal schema keys. Reject escaped names
      // rather than letting an encoded duplicate bypass exact key lookup.
      if (object && !value &&
          memchr(body + token.start, '\\', token.end - token.start)) return false;
      const char separator = children == 0 ? '\0' : value ? ':' : ',';
      if (!pixLiteJsonGap(body, cursor, token.start - string, separator)) return false;
      cursor = token.end + string;
      ++children;
    }
    if ((object && children % 2 != 0) ||
        !pixLiteJsonGap(body, cursor, container.end - 1)) return false;
  }
  return true;
}

inline int16_t pixLiteUniqueVersionField(const JsonDocument &doc, int16_t object,
                                         const char *name) {
  if (object < 0 || doc.token(object).type != JsonTokenType::Object) return -1;
  int16_t found = -1;
  for (int16_t key = object + 1; key < doc.count() &&
       doc.token(key).parent == object; key = doc.skip(key + 1)) {
    if (!doc.equals(key, name)) continue;
    if (found >= 0) return -1;
    found = key + 1;
  }
  return found;
}

inline int32_t pixLiteMinorVersion(const char *body, const JsonDocument &doc,
                                  int16_t index) {
  if (index < 0) return -1;
  const auto &token = doc.token(index);
  if (token.type != JsonTokenType::Primitive || token.start == token.end ||
      (body[token.start] == '0' && token.end - token.start > 1)) return -1;
  int32_t value = 0;
  for (int16_t i = token.start; i < token.end; ++i) {
    const int digit = body[i] - '0';
    if (digit < 0 || digit > 9 || value > (INT32_MAX - digit) / 10) return -1;
    value = value * 10 + digit;
  }
  return value;
}

inline int pixLiteHighestSupportedMinor(const char *body, JsonToken *tokens,
                                       size_t capacity) {
  constexpr int maxSupportedMinor = 9;
  if (!body || !tokens) return -1;
  // JsonLite stores signed 16-bit offsets, including the exclusive end.
  const size_t length = strlen(body);
  if (length >= INT16_MAX) return -1;
  JsonDocument doc(body, tokens, capacity);
  if (!doc.parse() || doc.skip(doc.root()) != doc.count() ||
      !pixLiteVersionJsonShape(body, doc, static_cast<int16_t>(length))) return -1;
  const int16_t result = pixLiteUniqueVersionField(doc, doc.root(), "result");
  const int16_t versions = pixLiteUniqueVersionField(doc, result, "apiVer");
  const int16_t count = doc.arrayLength(versions);
  int highest = -1;
  bool seenV1 = false;
  for (int16_t i = 0; i < count; ++i) {
    const int16_t entry = doc.arrayItem(versions, i);
    const int16_t major = pixLiteUniqueVersionField(doc, entry, "maj");
    const int16_t range = pixLiteUniqueVersionField(doc, entry, "min");
    if (major < 0 || doc.token(major).type != JsonTokenType::String ||
        doc.arrayLength(range) != 2) return -1;
    const int16_t lower = doc.arrayItem(range, 0);
    const int16_t upper = doc.arrayItem(range, 1);
    const int32_t min = pixLiteMinorVersion(body, doc, lower);
    const int32_t max = pixLiteMinorVersion(body, doc, upper);
    if (min < 0 || max < min) return -1;
    if (!doc.equals(major, "v1")) continue;
    if (seenV1) return -1;
    seenV1 = true;
    if (min <= maxSupportedMinor) {
      highest = max < maxSupportedMinor ? static_cast<int>(max) : maxSupportedMinor;
    }
  }
  return highest;
}

struct PixLiteApiError {
  bool present = false;
  int code = 0;
  char message[96]{};
};

/*
  PixLite API errors are carried in a top-level JSON "err" object. The HTTP
  status can still be 200, so callers must check both transport and API
  status before reporting success.
*/
inline bool inspectPixLiteResponse(
    const char *body,
    JsonToken *tokens,
    size_t tokenCapacity,
    PixLiteApiError &error) {
  error = PixLiteApiError{};
  JsonDocument document(body, tokens, tokenCapacity);
  if (!document.parse() ||
      document.token(document.root()).type != JsonTokenType::Object) {
    return false;
  }

  const int16_t errorObject = document.objectValue(document.root(), "err");
  if (errorObject < 0) return true;
  if (document.token(errorObject).type != JsonTokenType::Object) return false;

  error.present = true;
  error.code = static_cast<int>(
      document.integerValue(document.objectValue(errorObject, "code"), 0));
  const int16_t message = document.objectValue(errorObject, "msg");
  if (message >= 0) {
    document.stringValue(message, error.message, sizeof(error.message));
  }
  return true;
}

}  // namespace advatek
