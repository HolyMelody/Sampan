// json.h —— 手写的最小 JSON 值树与序列化
//
// 为什么要手写：约束里明确不许引第三方库，而本工具只需要“搭一棵对象树再打印成
// 一行 JSON”，用不到完整库的功能。字段顺序必须可控（信封里 ok 必须排第一），
// 所以对象用有序数组而不是哈希表。
//
// 解析（JsonParse）只给自检用：把子进程吐出来的那一行重新读回来，验证是合法
// JSON，而不是“我们自己觉得它是 JSON”。

#pragma once

#include <string>
#include <utility>
#include <vector>

struct JsonValue {
    enum Kind { kNull, kBool, kInt, kReal, kStr, kArr, kObj };

    Kind kind = kNull;
    bool b = false;
    long long i = 0;
    double d = 0.0;
    std::string s;                                     // UTF-8
    std::vector<JsonValue> arr;
    std::vector<std::pair<std::string, JsonValue>> obj;

    static JsonValue Null() { return JsonValue(); }
    static JsonValue Bool(bool v) {
        JsonValue j;
        j.kind = kBool;
        j.b = v;
        return j;
    }
    static JsonValue Int(long long v) {
        JsonValue j;
        j.kind = kInt;
        j.i = v;
        return j;
    }
    static JsonValue Real(double v) {
        JsonValue j;
        j.kind = kReal;
        j.d = v;
        return j;
    }
    static JsonValue Str(std::string v) {
        JsonValue j;
        j.kind = kStr;
        j.s = std::move(v);
        return j;
    }
    static JsonValue Array() {
        JsonValue j;
        j.kind = kArr;
        return j;
    }
    static JsonValue Object() {
        JsonValue j;
        j.kind = kObj;
        return j;
    }

    // 追加字段；key 用 ASCII 字面量，避免每次分配
    JsonValue& set(const char* key, JsonValue v) {
        obj.emplace_back(std::string(key), std::move(v));
        return *this;
    }
    JsonValue& push(JsonValue v) {
        arr.push_back(std::move(v));
        return *this;
    }

    // 取字段（找不到返回 nullptr），解析结果里查字段用
    const JsonValue* find(const std::string& key) const {
        for (const auto& kv : obj) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }
};

// pretty 只给人工排查用；AI 调用一律走紧凑单行
std::string JsonSerialize(const JsonValue& v, bool pretty);

// 严格解析：整串必须恰好是一个 JSON 值（允许首尾空白）。成功时写回 out。
bool JsonParse(const std::string& text, JsonValue* out);
