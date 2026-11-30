#pragma once

// JSON for the app's files and the RomM and GitHub responses, on top of yyjson
// (source/yyjson.c). Reading gives read-only views into a parsed Document; writing builds an
// object or array tree and serialises it. yyjson's types stay out of this header.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>

struct yyjson_doc;
struct yyjson_val;
struct yyjson_mut_doc;
struct yyjson_mut_val;

namespace romm::json {

// A value inside a Document, or nothing (a missing key, an index past the end). Every accessor is
// safe on nothing and on the wrong type: the typed getters return nullopt.
class Value {
public:
    Value() = default;

    explicit Value(yyjson_val* v) : v_(v) {}

    explicit operator bool() const { return v_ != nullptr; }

    bool isObject() const;
    bool isArray() const;
    bool isString() const;
    bool isNumber() const;
    bool isBool() const;
    bool isNull() const;

    // A member of an object.
    Value operator[](const char* key) const;

    Value operator[](const std::string& key) const { return (*this)[key.c_str()]; }

    std::optional<std::string> string() const;
    // Integers as they are; real numbers truncated towards zero and clamped to the int64 range.
    std::optional<int64_t> integer() const;
    std::optional<double> number() const;
    std::optional<bool> boolean() const;

    // Ids and similar: a string as it is, a number as text (whole numbers without a fraction, so
    // an id read as 2.0 goes back into a URL as "2"), anything else empty.
    std::string text() const;
    // A size or count: a non-negative number, else 0.
    uint64_t unsignedOr0() const;

    // The string, or `fallback` when this is not a string.
    std::string stringOr(const std::string& fallback = std::string()) const { return string().value_or(fallback); }

    // Elements of an array, or members of an object; 0 for anything else.
    size_t size() const;

    class ArrayRange;
    class ObjectRange;
    // for (json::Value item : value.items()) — empty unless this is an array.
    ArrayRange items() const;
    // for (auto [key, value] : value.members()) — empty unless this is an object.
    ObjectRange members() const;

    yyjson_val* raw() const { return v_; }

private:
    yyjson_val* v_{nullptr};
};

class Value::ArrayRange {
public:
    class iterator {
    public:
        iterator(yyjson_val* cur, size_t left) : cur_(cur), left_(left) {}

        Value operator*() const { return Value(cur_); }

        iterator& operator++();

        bool operator!=(const iterator& other) const { return left_ != other.left_; }

    private:
        yyjson_val* cur_;
        size_t left_;
    };

    ArrayRange(yyjson_val* first, size_t count) : first_(first), count_(count) {}

    iterator begin() const { return iterator(first_, count_); }

    iterator end() const { return iterator(nullptr, 0); }

private:
    yyjson_val* first_;
    size_t count_;
};

class Value::ObjectRange {
public:
    class iterator {
    public:
        iterator(yyjson_val* key, size_t left) : key_(key), left_(left) {}

        std::pair<std::string, Value> operator*() const;
        iterator& operator++();

        bool operator!=(const iterator& other) const { return left_ != other.left_; }

    private:
        yyjson_val* key_;
        size_t left_;
    };

    ObjectRange(yyjson_val* firstKey, size_t count) : firstKey_(firstKey), count_(count) {}

    iterator begin() const { return iterator(firstKey_, count_); }

    iterator end() const { return iterator(nullptr, 0); }

private:
    yyjson_val* firstKey_;
    size_t count_;
};

// A parsed document. Values point into it, so it must outlive them.
// Accepted beyond strict JSON: trailing commas, comments, a UTF-8 byte order mark, and invalid
// UTF-8 inside strings (passed through), since config files are edited by hand and titles come
// from scraped metadata.
class Document {
public:
    Document();
    ~Document();
    Document(Document&&) noexcept;
    Document& operator=(Document&&) noexcept;

    // False with `error` set (position and reason) when `text` is not JSON.
    bool parse(const std::string& text, std::string* error = nullptr);
    Value root() const;

private:
    struct Free {
        void operator()(yyjson_doc* d) const;
    };

    std::unique_ptr<yyjson_doc, Free> doc_;
};

class Builder;

// An object or array being built. Strings and keys are copied, so temporaries are fine.
class Node {
public:
    Node& set(const char* key, const std::string& value);

    Node& set(const char* key, const char* value) { return set(key, std::string(value)); }

    Node& set(const char* key, int64_t value);
    Node& set(const char* key, uint64_t value);

    Node& set(const char* key, int value) { return set(key, static_cast<int64_t>(value)); }

    Node& set(const char* key, bool value);
    Node& set(const char* key, const Node& child);
    // A copy of a value read from a Document, whatever its type.
    Node& set(const char* key, Value value);

    Node& push(const std::string& value);

    Node& push(const char* value) { return push(std::string(value)); }

    Node& push(const Node& child);

private:
    friend class Builder;

    Node(yyjson_mut_doc* doc, yyjson_mut_val* val) : doc_(doc), val_(val) {}

    yyjson_mut_doc* doc_;
    yyjson_mut_val* val_;
};

// Owns the nodes of one document being written.
class Builder {
public:
    Builder();
    ~Builder();
    Builder(const Builder&) = delete;
    Builder& operator=(const Builder&) = delete;

    Node object();
    Node array();
    // Serialise `root` (compact, or indented with `pretty`). Empty only if memory runs out.
    std::string write(const Node& root, bool pretty = false) const;

private:
    yyjson_mut_doc* doc_;
};

} // namespace romm::json
