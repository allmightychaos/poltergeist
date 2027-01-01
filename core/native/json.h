// Kleiner JSON-Leser/-Schreiber. Zahlen bleiben als Text erhalten, die Reihenfolge der Schlüssel auch. Ungültiges UTF-8 wird abgelehnt.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

struct Json {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    std::string s;                // Str: Wert (UTF-8), Num: Zahl als Text
    std::vector<std::string> k;   // Obj: Schlüssel, parallel zu a
    std::vector<Json> a;          // Arr/Obj: Werte

    Json() = default;
    Json(bool v) : type(Bool), b(v) {}
    Json(const char* v) : type(Str), s(v) {}
    Json(const std::string& v) : type(Str), s(v) {}
    static Json object() { Json j; j.type = Obj; return j; }
    static Json array() { Json j; j.type = Arr; return j; }
    static Json number(long long v) { Json j; j.type = Num; j.s = std::to_string(v); return j; }

    const Json* find(const std::string& key) const {
        if (type == Obj) for (size_t i = 0; i < k.size(); i++) if (k[i] == key) return &a[i];
        return nullptr;
    }
    Json& operator[](const std::string& key) {   // legt fehlende Schlüssel an
        if (type != Obj) *this = object();
        for (size_t i = 0; i < k.size(); i++) if (k[i] == key) return a[i];
        k.push_back(key);
        a.emplace_back();
        return a.back();
    }
    std::string str(const std::string& key, const std::string& def = "") const {
        auto j = find(key);
        return j && j->type == Str ? j->s : def;
    }
    long long num(const std::string& key, long long def) const {
        auto j = find(key);
        return j && j->type == Num ? atoll(j->s.c_str()) : def;
    }
    bool flag(const std::string& key, bool def) const {
        auto j = find(key);
        return j && j->type == Bool ? j->b : def;
    }

    static void quote(const std::string& v, std::string& out) {
        out += '"';
        for (unsigned char c : v) {
            if (c == '"' || c == '\\') { out += '\\'; out += (char)c; }
            else if (c == '\n') out += "\\n";
            else if (c == '\r') out += "\\r";
            else if (c == '\t') out += "\\t";
            else if (c < 0x20) { char t[8]; sprintf_s(t, "\\u%04x", c); out += t; }
            else out += (char)c;
        }
        out += '"';
    }
    // indent < 0: kompakt
    std::string dump(int indent = -1, int level = 0) const {
        std::string out;
        switch (type) {
        case Null: return "null";
        case Bool: return b ? "true" : "false";
        case Num: return s;
        case Str: quote(s, out); return out;
        default: break;
        }
        bool obj = type == Obj;
        if (a.empty()) return obj ? "{}" : "[]";
        std::string nl = indent < 0 ? "" : "\n" + std::string((size_t)indent * (level + 1), ' ');
        out = obj ? "{" : "[";
        for (size_t i = 0; i < a.size(); i++) {
            if (i) out += indent < 0 ? ", " : ",";
            out += nl;
            if (obj) { quote(k[i], out); out += ": "; }
            out += a[i].dump(indent, level + 1);
        }
        if (indent >= 0) out += "\n" + std::string((size_t)indent * level, ' ');
        return out + (obj ? "}" : "]");
    }

    static bool parse(const std::string& text, Json& out) {
        Parser p{ text.data(), text.data() + text.size() };
        if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) p.p += 3;   // PowerShell 5.1 schreibt ein BOM
        Json j;
        if (!p.value(j, 0)) return false;
        p.ws();
        if (p.p != p.end) return false;
        out = std::move(j);
        return true;
    }

private:
    struct Parser {
        const char *p, *end;
        void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++; }
        bool lit(const char* w) {
            size_t n = strlen(w);
            if ((size_t)(end - p) < n || memcmp(p, w, n)) return false;
            p += n;
            return true;
        }
        bool hex4(unsigned& v) {
            if (end - p < 4) return false;
            v = 0;
            for (int i = 0; i < 4; i++) {
                char c = *p++;
                v <<= 4;
                if (c >= '0' && c <= '9') v |= c - '0';
                else if ((c | 32) >= 'a' && (c | 32) <= 'f') v |= (c | 32) - 'a' + 10;
                else return false;
            }
            return true;
        }
        static void utf8(unsigned c, std::string& o) {
            if (c < 0x80) { o += (char)c; return; }
            if (c < 0x800) o += (char)(0xC0 | c >> 6);
            else {
                if (c < 0x10000) o += (char)(0xE0 | c >> 12);
                else { o += (char)(0xF0 | c >> 18); o += (char)(0x80 | (c >> 12 & 63)); }
                o += (char)(0x80 | (c >> 6 & 63));
            }
            o += (char)(0x80 | (c & 63));
        }
        bool utf8_rest(unsigned char lead, std::string& o) {   // lead (>= 0x80) steht schon, die Folgebytes prüfen: keine kurzen Formen, keine Surrogate, höchstens U+10FFFF
            int n = lead >= 0xC2 && lead <= 0xDF ? 1 : lead >= 0xE0 && lead <= 0xEF ? 2 : lead >= 0xF0 && lead <= 0xF4 ? 3 : 0;
            if (!n || end - p < n) return false;
            unsigned char c1 = (unsigned char)*p;
            if ((lead == 0xE0 && c1 < 0xA0) || (lead == 0xED && c1 > 0x9F) || (lead == 0xF0 && c1 < 0x90) || (lead == 0xF4 && c1 > 0x8F)) return false;
            o += (char)lead;
            for (int i = 0; i < n; i++, p++) {
                if (((unsigned char)*p & 0xC0) != 0x80) return false;
                o += *p;
            }
            return true;
        }
        bool text(std::string& o) {
            if (p >= end || *p++ != '"') return false;
            while (p < end) {
                char c = *p++;
                if (c == '"') return true;
                if ((unsigned char)c < 0x20) return false;
                if ((unsigned char)c >= 0x80) { if (!utf8_rest((unsigned char)c, o)) return false; continue; }
                if (c != '\\') { o += c; continue; }
                if (p >= end) return false;
                switch (c = *p++) {
                case '"': case '\\': case '/': o += c; break;
                case 'b': o += '\b'; break;
                case 'f': o += '\f'; break;
                case 'n': o += '\n'; break;
                case 'r': o += '\r'; break;
                case 't': o += '\t'; break;
                case 'u': {
                    unsigned u, v;
                    if (!hex4(u)) return false;
                    if (u >= 0xD800 && u < 0xDC00) {
                        if (!lit("\\u") || !hex4(v) || v < 0xDC00 || v > 0xDFFF) return false;
                        u = 0x10000 + ((u - 0xD800) << 10) + (v - 0xDC00);
                    } else if (u >= 0xDC00 && u < 0xE000) return false;
                    utf8(u, o);
                    break;
                }
                default: return false;
                }
            }
            return false;
        }
        bool value(Json& j, int depth) {
            if (depth > 16) return false;
            ws();
            if (p >= end) return false;
            if (*p == '{' || *p == '[') {
                bool obj = *p++ == '{';
                char close = obj ? '}' : ']';
                j.type = obj ? Obj : Arr;
                ws();
                if (p < end && *p == close) { p++; return true; }
                for (;;) {
                    std::string key;
                    if (obj) {
                        ws();
                        if (!text(key)) return false;
                        ws();
                        if (p >= end || *p++ != ':') return false;
                    }
                    Json v;
                    if (!value(v, depth + 1)) return false;
                    if (obj) j[key] = std::move(v); else j.a.push_back(std::move(v));
                    ws();
                    if (p >= end) return false;
                    char c = *p++;
                    if (c == close) return true;
                    if (c != ',') return false;
                }
            }
            if (*p == '"') { j.type = Str; return text(j.s); }
            if (lit("true")) { j = Json(true); return true; }
            if (lit("false")) { j = Json(false); return true; }
            if (lit("null")) return true;
            const char* start = p;   // Zahl streng nach der JSON-Grammatik: sie wird unverändert wieder ausgegeben
            auto digits = [&] { const char* s = p; while (p < end && *p >= '0' && *p <= '9') p++; return p > s; };
            if (*p == '-') p++;
            if (p < end && *p == '0') p++;
            else if (!digits()) return false;
            if (p < end && *p == '.') { p++; if (!digits()) return false; }
            if (p < end && (*p == 'e' || *p == 'E')) {
                p++;
                if (p < end && (*p == '+' || *p == '-')) p++;
                if (!digits()) return false;
            }
            j.type = Num;
            j.s.assign(start, p);
            return true;
        }
    };
};
