#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace rpa {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    using Array = std::vector<Json>;
    using Object = std::vector<std::pair<std::string, Json>>;

    Json() : type_(Type::Null) {}
    Json(std::nullptr_t) : type_(Type::Null) {}
    Json(bool v) : type_(Type::Bool), bool_(v) {}
    Json(int v) : type_(Type::Number), num_(static_cast<double>(v)), isInt_(true), intVal_(v) {}
    Json(int64_t v) : type_(Type::Number), num_(static_cast<double>(v)), isInt_(true), intVal_(v) {}
    Json(uint64_t v) : type_(Type::Number), num_(static_cast<double>(v)), isInt_(true), intVal_(static_cast<int64_t>(v)) {}
    Json(double v) : type_(Type::Number), num_(v), isInt_(false) {}
    Json(const char* s) : type_(Type::String), str_(s ? s : "") {}
    Json(std::string s) : type_(Type::String), str_(std::move(s)) {}
    Json(Array a) : type_(Type::Array), arr_(std::move(a)) {}
    Json(Object o) : type_(Type::Object), obj_(std::move(o)) {}

    static Json MakeObject() { return Json(Object{}); }
    static Json MakeArray() { return Json(Array{}); }

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isBool() const { return type_ == Type::Bool; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isInt() const { return type_ == Type::Number && isInt_; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    bool asBool(bool def = false) const { return isBool() ? bool_ : def; }
    double asDouble(double def = 0.0) const { return isNumber() ? num_ : def; }
    int64_t asInt(int64_t def = 0) const {
        if (!isNumber()) return def;
        if (isInt_) return intVal_;
        if (!std::isfinite(num_) || num_ < -9223372036854775808.0 || num_ >= 9223372036854775808.0) {
            return def;
        }
        return static_cast<int64_t>(num_);
    }
    const std::string& asString() const {
        static const std::string kEmpty;
        return isString() ? str_ : kEmpty;
    }
    std::string asStringOr(const std::string& def) const { return isString() ? str_ : def; }

    const Array& asArray() const {
        static const Array kEmpty;
        return isArray() ? arr_ : kEmpty;
    }
    Array& asArrayMut() {
        if (type_ != Type::Array) {
            *this = MakeArray();
        }
        return arr_;
    }

    const Object& asObject() const {
        static const Object kEmpty;
        return isObject() ? obj_ : kEmpty;
    }
    Object& asObjectMut() {
        if (type_ != Type::Object) {
            *this = MakeObject();
        }
        return obj_;
    }

    void push(Json v) { asArrayMut().push_back(std::move(v)); }

    bool has(const std::string& key) const;
    const Json* get(const std::string& key) const;
    Json* getMut(const std::string& key);
    Json& operator[](const std::string& key);

    std::string getString(const std::string& key, const std::string& def = "") const;
    int64_t getInt(const std::string& key, int64_t def = 0) const;
    double getDouble(const std::string& key, double def = 0.0) const;
    bool getBool(const std::string& key, bool def = false) const;

    size_t size() const;

    std::string dump(int indent = -1) const;

    static bool Parse(const std::string& text, Json& out, std::string* err = nullptr);

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    double num_ = 0.0;
    bool isInt_ = false;
    int64_t intVal_ = 0;
    std::string str_;
    Array arr_;
    Object obj_;
};

}  // namespace rpa
