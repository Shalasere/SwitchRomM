#include "romm/json.hpp"

#include "yyjson.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <sstream>

namespace romm::json {

namespace {

constexpr yyjson_read_flag kReadFlags = YYJSON_READ_ALLOW_TRAILING_COMMAS | YYJSON_READ_ALLOW_COMMENTS |
                                        YYJSON_READ_ALLOW_BOM | YYJSON_READ_ALLOW_INVALID_UNICODE;

} // namespace

bool Value::isObject() const {
    return yyjson_is_obj(v_);
}

bool Value::isArray() const {
    return yyjson_is_arr(v_);
}

bool Value::isString() const {
    return yyjson_is_str(v_);
}

bool Value::isNumber() const {
    return yyjson_is_num(v_);
}

bool Value::isBool() const {
    return yyjson_is_bool(v_);
}

bool Value::isNull() const {
    return yyjson_is_null(v_);
}

Value Value::operator[](const char* key) const {
    return Value(yyjson_obj_get(v_, key));
}

std::optional<std::string> Value::string() const {
    if (!yyjson_is_str(v_)) {
        return std::nullopt;
    }
    return std::string(yyjson_get_str(v_), yyjson_get_len(v_));
}

std::optional<int64_t> Value::integer() const {
    if (yyjson_is_sint(v_)) {
        return yyjson_get_sint(v_);
    }
    if (yyjson_is_uint(v_)) {
        const uint64_t u = yyjson_get_uint(v_);
        return u > static_cast<uint64_t>(INT64_MAX) ? INT64_MAX : static_cast<int64_t>(u);
    }
    if (yyjson_is_real(v_)) {
        const double d = yyjson_get_real(v_);
        if (std::isnan(d)) {
            return std::nullopt;
        }
        if (d >= 9.2e18) {
            return INT64_MAX;
        }
        if (d <= -9.2e18) {
            return INT64_MIN;
        }
        return static_cast<int64_t>(d);
    }
    return std::nullopt;
}

std::optional<double> Value::number() const {
    if (!yyjson_is_num(v_)) {
        return std::nullopt;
    }
    return yyjson_get_num(v_);
}

std::optional<bool> Value::boolean() const {
    if (!yyjson_is_bool(v_)) {
        return std::nullopt;
    }
    return yyjson_get_bool(v_);
}

std::string Value::text() const {
    if (yyjson_is_str(v_)) {
        return std::string(yyjson_get_str(v_), yyjson_get_len(v_));
    }
    if (yyjson_is_sint(v_)) {
        return std::to_string(yyjson_get_sint(v_));
    }
    if (yyjson_is_uint(v_)) {
        return std::to_string(yyjson_get_uint(v_));
    }
    if (yyjson_is_real(v_)) {
        const double n = yyjson_get_real(v_);
        if (!std::isfinite(n)) {
            return std::string();
        }
        const double r = std::round(n);
        if (std::fabs(n - r) < 1e-9 && std::fabs(r) <= 9e15) {
            return std::to_string(static_cast<int64_t>(r));
        }
        std::ostringstream oss;
        oss << std::setprecision(17) << n;
        return oss.str();
    }
    return std::string();
}

uint64_t Value::unsignedOr0() const {
    if (yyjson_is_uint(v_)) {
        return yyjson_get_uint(v_);
    }
    if (yyjson_is_sint(v_)) {
        const int64_t i = yyjson_get_sint(v_);
        return i > 0 ? static_cast<uint64_t>(i) : 0;
    }
    if (yyjson_is_real(v_)) {
        const double d = yyjson_get_real(v_);
        return std::isfinite(d) && d > 0 ? (d >= 1.8e19 ? UINT64_MAX : static_cast<uint64_t>(d)) : 0;
    }
    return 0;
}

size_t Value::size() const {
    if (yyjson_is_arr(v_)) {
        return yyjson_arr_size(v_);
    }
    if (yyjson_is_obj(v_)) {
        return yyjson_obj_size(v_);
    }
    return 0;
}

Value::ArrayRange Value::items() const {
    if (!yyjson_is_arr(v_)) {
        return ArrayRange(nullptr, 0);
    }
    return ArrayRange(yyjson_arr_get_first(v_), yyjson_arr_size(v_));
}

Value::ObjectRange Value::members() const {
    if (!yyjson_is_obj(v_) || yyjson_obj_size(v_) == 0) {
        return ObjectRange(nullptr, 0);
    }
    // In yyjson's layout an object's first key directly follows the object value.
    return ObjectRange(unsafe_yyjson_get_first(v_), yyjson_obj_size(v_));
}

Value::ArrayRange::iterator& Value::ArrayRange::iterator::operator++() {
    if (left_ > 0) {
        --left_;
        cur_ = left_ > 0 ? unsafe_yyjson_get_next(cur_) : nullptr;
    }
    return *this;
}

std::pair<std::string, Value> Value::ObjectRange::iterator::operator*() const {
    return {std::string(yyjson_get_str(key_), yyjson_get_len(key_)), Value(key_ + 1)};
}

Value::ObjectRange::iterator& Value::ObjectRange::iterator::operator++() {
    if (left_ > 0) {
        --left_;
        // The next key follows this key's value (and everything nested inside it).
        key_ = left_ > 0 ? unsafe_yyjson_get_next(key_ + 1) : nullptr;
    }
    return *this;
}

void Document::Free::operator()(yyjson_doc* d) const {
    yyjson_doc_free(d);
}

Document::Document() = default;
Document::~Document() = default;
Document::Document(Document&&) noexcept = default;
Document& Document::operator=(Document&&) noexcept = default;

bool Document::parse(const std::string& text, std::string* error) {
    yyjson_read_err err{};
    doc_.reset(yyjson_read_opts(const_cast<char*>(text.data()), text.size(), kReadFlags, nullptr, &err));
    if (!doc_) {
        if (error) {
            *error = std::string(err.msg ? err.msg : "invalid JSON") + " at byte " + std::to_string(err.pos);
        }
        return false;
    }
    return true;
}

Value Document::root() const {
    return Value(doc_ ? yyjson_doc_get_root(doc_.get()) : nullptr);
}

Node& Node::set(const char* key, const std::string& value) {
    yyjson_mut_obj_put(val_, yyjson_mut_strcpy(doc_, key), yyjson_mut_strncpy(doc_, value.data(), value.size()));
    return *this;
}

Node& Node::set(const char* key, int64_t value) {
    yyjson_mut_obj_put(val_, yyjson_mut_strcpy(doc_, key), yyjson_mut_sint(doc_, value));
    return *this;
}

Node& Node::set(const char* key, uint64_t value) {
    yyjson_mut_obj_put(val_, yyjson_mut_strcpy(doc_, key), yyjson_mut_uint(doc_, value));
    return *this;
}

Node& Node::set(const char* key, bool value) {
    yyjson_mut_obj_put(val_, yyjson_mut_strcpy(doc_, key), yyjson_mut_bool(doc_, value));
    return *this;
}

Node& Node::set(const char* key, const Node& child) {
    yyjson_mut_obj_put(val_, yyjson_mut_strcpy(doc_, key), child.val_);
    return *this;
}

Node& Node::set(const char* key, Value value) {
    if (yyjson_mut_val* copy = yyjson_val_mut_copy(doc_, value.raw())) {
        yyjson_mut_obj_put(val_, yyjson_mut_strcpy(doc_, key), copy);
    }
    return *this;
}

Node& Node::push(const std::string& value) {
    yyjson_mut_arr_append(val_, yyjson_mut_strncpy(doc_, value.data(), value.size()));
    return *this;
}

Node& Node::push(const Node& child) {
    yyjson_mut_arr_append(val_, child.val_);
    return *this;
}

Builder::Builder() : doc_(yyjson_mut_doc_new(nullptr)) {}

Builder::~Builder() {
    yyjson_mut_doc_free(doc_);
}

Node Builder::object() {
    return Node(doc_, yyjson_mut_obj(doc_));
}

Node Builder::array() {
    return Node(doc_, yyjson_mut_arr(doc_));
}

std::string Builder::write(const Node& root, bool pretty) const {
    const yyjson_write_flag flags =
        YYJSON_WRITE_ALLOW_INVALID_UNICODE | (pretty ? YYJSON_WRITE_PRETTY_TWO_SPACES : YYJSON_WRITE_NOFLAG);
    size_t len = 0;
    char* text = yyjson_mut_val_write(root.val_, flags, &len);
    if (!text) {
        return std::string();
    }
    std::string out(text, len);
    std::free(text);
    return out;
}

} // namespace romm::json
