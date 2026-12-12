// dnac v0.1 -- clean-room DNA-IR compiler prototype
// parser + static checker + conservative @budget gate + C++17/Rust emitters
//
// This file intentionally contains no private solver technology.  The @solve
// backend emitted here is a small textbook finite-domain backtracker.
//
// Build: g++ -std=c++17 -O2 -Wall -Wextra -Werror -o dnac.exe compiler/dnac.cpp

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <limits>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <direct.h>
#endif

using std::string;
using std::vector;

namespace {

static const char kSpecRefreshHint[] = "Run 'dnac spec --brief' to refresh all 23 primitives.";

static bool identChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

static string correctiveError(const string& code, int line, string message) {
    while (!message.empty() && message.back() == '.') message.pop_back();
    return "error[" + code + "]: " + message + " (line " + std::to_string(line) + "). " + kSpecRefreshHint;
}

static size_t findWord(const string& text, const string& word, size_t start = 0) {
    size_t pos = start;
    while ((pos = text.find(word, pos)) != string::npos) {
        const size_t end = pos + word.size();
        const bool leftOk = pos == 0 || !identChar(text[pos - 1]);
        const bool rightOk = end >= text.size() || !identChar(text[end]);
        if (leftOk && rightOk) return pos;
        pos = end;
    }
    return string::npos;
}

static string trimCopy(const string& s) {
    size_t first = 0;
    while (first < s.size() && std::isspace(static_cast<unsigned char>(s[first]))) ++first;
    size_t last = s.size();
    while (last > first && std::isspace(static_cast<unsigned char>(s[last - 1]))) --last;
    return s.substr(first, last - first);
}

static bool startsWithWord(const string& text, const string& word) {
    return text.size() >= word.size() && text.compare(0, word.size(), word) == 0 &&
           (text.size() == word.size() || !identChar(text[word.size()]));
}

static size_t skipSpaces(const string& text, size_t pos) {
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) ++pos;
    return pos;
}

static bool wordFollowedByNameAndParen(const string& line, const string& word) {
    size_t pos = findWord(line, word);
    if (pos == string::npos) return false;
    pos = skipSpaces(line, pos + word.size());
    if (pos >= line.size() || !(std::isalpha(static_cast<unsigned char>(line[pos])) || line[pos] == '_')) return false;
    while (pos < line.size() && identChar(line[pos])) ++pos;
    pos = skipSpaces(line, pos);
    return pos < line.size() && line[pos] == '(';
}

static bool shapedWhileLoop(const string& line, const string& trimmed) {
    const size_t pos = findWord(line, "while");
    if (pos == string::npos || !startsWithWord(trimmed, "while")) return false;
    const size_t after = skipSpaces(line, pos + 5);
    if (after >= line.size()) return false;
    return line[after] == '(' || trimmed.back() == '{' || trimmed.back() == ':';
}

static bool shapedPrintfCall(const string& line) {
    const size_t pos = findWord(line, "printf");
    if (pos == string::npos) return false;
    const size_t after = skipSpaces(line, pos + 6);
    return after < line.size() && line[after] == '(';
}

static bool shapedCoutUse(const string& line) {
    const size_t pos = findWord(line, "cout");
    if (pos == string::npos) return false;
    const size_t after = skipSpaces(line, pos + 4);
    return after + 1 < line.size() && line[after] == '<' && line[after + 1] == '<';
}

static bool shapedClassDecl(const string& line, const string& trimmed) {
    const size_t pos = findWord(line, "class");
    if (pos == string::npos || !startsWithWord(trimmed, "class")) return false;
    size_t after = skipSpaces(line, pos + 5);
    if (after >= line.size() || !(std::isalpha(static_cast<unsigned char>(line[after])) || line[after] == '_')) return false;
    while (after < line.size() && identChar(line[after])) ++after;
    after = skipSpaces(line, after);
    return after < line.size() && (line[after] == '{' || line[after] == ':' || line[after] == '(');
}

static bool javascriptStyleVar(const string& line) {
    size_t pos = findWord(line, "var");
    if (pos == string::npos) return false;
    pos = skipSpaces(line, pos + 3);
    if (pos >= line.size() || !(std::isalpha(static_cast<unsigned char>(line[pos])) || line[pos] == '_')) return false;
    while (pos < line.size() && identChar(line[pos])) ++pos;
    pos = skipSpaces(line, pos);
    if (pos >= line.size()) return false;
    if (line[pos] == '=' || line[pos] == ';') return true;
    if (line[pos] != ':') return false;
    const size_t eq = line.find('=', pos);
    const size_t domain = findWord(line, "domain", pos);
    return eq != string::npos && (domain == string::npos || eq < domain);
}

static bool pythonBlockColon(const string& trimmed) {
    if (trimmed.empty() || trimmed.back() != ':') return false;
    static const char* words[] = {"def", "class", "if", "elif", "else", "for", "while", "try", "except", "finally", "with"};
    for (const char* word : words) {
        if (startsWithWord(trimmed, word)) return true;
    }
    return false;
}

// Cheap pre-parse orientation scan. DNA has no string literals, so stripping
// // comments line-by-line is sufficient for these foreign-syntax heuristics.
static void scanConfusedSyntax(const string& src) {
    std::istringstream in(src);
    string raw;
    int lineNo = 0;
    while (std::getline(in, raw)) {
        ++lineNo;
        string line = raw;
        const size_t comment = line.find("//");
        if (comment != string::npos) line.erase(comment);
        const string trimmed = trimCopy(line);
        if (trimmed.empty()) continue;

        const size_t forPos = findWord(line, "for");
        if (forPos != string::npos) {
            const size_t after = skipSpaces(line, forPos + 3);
            if (after < line.size() && line[after] == '(') {
                throw std::runtime_error(correctiveError(
                    "E001", lineNo,
                    "C-style for-loop is not valid in .dna - use 'for i in 0..N { ... }'"));
            }
        }
        if (shapedWhileLoop(line, trimmed)) {
            throw std::runtime_error(correctiveError(
                "E002", lineNo,
                "while-loop is not valid in .dna - use a compile-time bounded 'for i in 0..N { ... }' loop instead"));
        }
        static const char* fnWords[] = {"def", "func", "fn"};
        for (const char* word : fnWords) {
            if (wordFollowedByNameAndParen(line, word)) {
                throw std::runtime_error(correctiveError(
                    "E003", lineNo,
                    string(word) + " function syntax is not valid in .dna - declare exact work with '@exact name(...) -> type { ... }' or search with '@solve name(...) { ... }'"));
            }
        }
        if (javascriptStyleVar(line)) {
            throw std::runtime_error(correctiveError(
                "E004", lineNo,
                "JavaScript-style var declaration is not valid in .dna - use 'let x: scalar = expr;' in @exact or 'var x: type domain LO..HI;' in @solve"));
        }
        if (shapedPrintfCall(line) || shapedCoutUse(line)) {
            throw std::runtime_error(correctiveError(
                "E005", lineNo,
                "printf/cout I/O is not valid in .dna - return values through @exact or @export instead"));
        }
        if (shapedClassDecl(line, trimmed)) {
            throw std::runtime_error(correctiveError(
                "E006", lineNo,
                "class syntax is not valid in .dna - use '@data Name { field: type; }' for fixed-layout records"));
        }
        if (pythonBlockColon(trimmed)) {
            throw std::runtime_error(correctiveError(
                "E007", lineNo,
                "Python-style ':' indentation blocks are not valid in .dna - use braces '{ ... }' and terminate statements with ';'"));
        }
        if (trimmed.rfind("#include", 0) == 0) {
            throw std::runtime_error(correctiveError(
                "E008", lineNo,
                "#include is not valid in .dna - modules are self-contained; use @data and the 23 primitives instead of C/C++ imports"));
        }
        // v0.1.1: foreign operator/keyword diagnostics.  These characters and
        // keywords never appear in valid .dna v0.1, so any occurrence is a
        // foreign-syntax slip and deserves a corrective hint rather than a
        // generic lexer failure.
        if (line.find("++") != string::npos || line.find("--") != string::npos) {
            throw std::runtime_error(correctiveError(
                "E011", lineNo,
                "increment/decrement operators are not valid in .dna - arithmetic is explicit: 'let x: i64 = x + 1;' style expressions only"));
        }
        if (wordFollowedByNameAndParen(line, "if") || trimmed == "if" || trimmed.rfind("if ", 0) == 0 ||
            trimmed.rfind("else", 0) == 0) {
            throw std::runtime_error(correctiveError(
                "E012", lineNo,
                "if/else branching is not in the .dna v0.1 primitive set - @exact code is branchless straight-line arithmetic; restructure with assert guards or arithmetic selection (branchless select is a planned v0.2 primitive)"));
        }
        for (size_t ci = 0; ci < line.size(); ++ci) {
            char ch = line[ci];
            if (ch == '%' || ch == '^' || ch == '&' || ch == '|' || ch == '~') {
                string opname = ch == '%' ? "modulo/remainder" : ch == '^' ? "bitwise xor" : ch == '&' ? "bitwise and" : ch == '|' ? "bitwise or" : "bitwise not";
                throw std::runtime_error(correctiveError(
                    "E013", lineNo,
                    opname + " is not in the .dna v0.1 primitive set - only + - * / arithmetic and == != < <= > >= comparisons exist; bit operations are planned v0.2 primitives"));
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Lexer
// ---------------------------------------------------------------------------

enum TK {
    T_EOF, T_IDENT, T_INT, T_AT,
    T_SEMI, T_COMMA, T_LP, T_RP, T_LB, T_RB, T_LSQ, T_RSQ, T_DOT, T_COLON,
    T_ASSIGN, T_EQ, T_NE, T_LE, T_GE, T_LT, T_GT, T_PLUS, T_MINUS, T_STAR,
    T_SLASH, T_DOTDOT, T_ARROW
};

struct Tok {
    TK k;
    string s;
    long long v = 0;
    int line = 1;
};

static Tok punctuation(TK k, int line) {
    Tok t;
    t.k = k;
    t.line = line;
    return t;
}

struct Lexer {
    string src;
    size_t p = 0;
    int line = 1;

    explicit Lexer(string s) : src(std::move(s)) {}

    char peek(size_t off = 0) const {
        return p + off < src.size() ? src[p + off] : '\0';
    }

    vector<Tok> run() {
        vector<Tok> out;
        while (true) {
            char c = peek();
            if (c == '\0') {
                out.push_back(punctuation(T_EOF, line));
                break;
            }
            if (c == '\n') {
                ++line;
                ++p;
                continue;
            }
            if (std::isspace(static_cast<unsigned char>(c))) {
                ++p;
                continue;
            }
            if (c == '/' && peek(1) == '/') {
                while (peek() != '\0' && peek() != '\n') ++p;
                continue;
            }
            if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
                string w;
                int startLine = line;
                while (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_') {
                    w += src[p++];
                }
                out.push_back({T_IDENT, w, 0, startLine});
                continue;
            }
            if (std::isdigit(static_cast<unsigned char>(c))) {
                long long v = 0;
                int startLine = line;
                while (std::isdigit(static_cast<unsigned char>(peek()))) {
                    v = v * 10 + (src[p++] - '0');
                }
                out.push_back({T_INT, "", v, startLine});
                continue;
            }
            if (c == '@') {
                ++p;
                string w;
                int startLine = line;
                while (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_') {
                    w += src[p++];
                }
                if (w.empty()) throw std::runtime_error("line " + std::to_string(line) + ": bare '@'");
                out.push_back({T_AT, w, 0, startLine});
                continue;
            }

            int startLine = line;
            ++p;
            switch (c) {
                case ';': out.push_back(punctuation(T_SEMI, startLine)); break;
                case ',': out.push_back(punctuation(T_COMMA, startLine)); break;
                case '(': out.push_back(punctuation(T_LP, startLine)); break;
                case ')': out.push_back(punctuation(T_RP, startLine)); break;
                case '{': out.push_back(punctuation(T_LB, startLine)); break;
                case '}': out.push_back(punctuation(T_RB, startLine)); break;
                case '[': out.push_back(punctuation(T_LSQ, startLine)); break;
                case ']': out.push_back(punctuation(T_RSQ, startLine)); break;
                case ':': out.push_back(punctuation(T_COLON, startLine)); break;
                case '+': out.push_back(punctuation(T_PLUS, startLine)); break;
                case '*': out.push_back(punctuation(T_STAR, startLine)); break;
                case '/': out.push_back(punctuation(T_SLASH, startLine)); break;
                case '-':
                    if (peek() == '>') { ++p; out.push_back(punctuation(T_ARROW, startLine)); }
                    else out.push_back(punctuation(T_MINUS, startLine));
                    break;
                case '.':
                    if (peek() == '.') { ++p; out.push_back(punctuation(T_DOTDOT, startLine)); }
                    else out.push_back(punctuation(T_DOT, startLine));
                    break;
                case '=':
                    if (peek() == '=') { ++p; out.push_back(punctuation(T_EQ, startLine)); }
                    else out.push_back(punctuation(T_ASSIGN, startLine));
                    break;
                case '!':
                    if (peek() == '=') { ++p; out.push_back(punctuation(T_NE, startLine)); }
                    else throw std::runtime_error("line " + std::to_string(startLine) + ": bare '!' unsupported");
                    break;
                case '<':
                    if (peek() == '=') { ++p; out.push_back(punctuation(T_LE, startLine)); }
                    else out.push_back(punctuation(T_LT, startLine));
                    break;
                case '>':
                    if (peek() == '=') { ++p; out.push_back(punctuation(T_GE, startLine)); }
                    else out.push_back(punctuation(T_GT, startLine));
                    break;
                default:
                    throw std::runtime_error("line " + std::to_string(startLine) + ": unexpected character");
            }
        }
        return out;
    }
};

// ---------------------------------------------------------------------------
// AST
// ---------------------------------------------------------------------------

struct ScalarType {
    string name;   // bool u8 i32 i64 u64 exact
    int bits = 0;  // exact<W>

    int size() const {
        if (name == "bool" || name == "u8") return 1;
        if (name == "i32") return 4;
        return 8;
    }
    int align() const { return size(); }
    bool isBool() const { return name == "bool"; }
};

static bool sameScalar(const ScalarType& a, const ScalarType& b) {
    return a.name == b.name && a.bits == b.bits;
}

struct TypeExpr {
    ScalarType st;
    int kind = 0;  // 0 scalar, 1 vec, 2 grid
    int n = 0;
    int r = 0;
    int c = 0;

    long long count() const {
        if (kind == 0) return 1;
        if (kind == 1) return n;
        return static_cast<long long>(r) * c;
    }
    long long bytes() const { return static_cast<long long>(st.size()) * count(); }
    int align() const { return st.align(); }
};

static bool sameType(const TypeExpr& a, const TypeExpr& b) {
    return sameScalar(a.st, b.st) && a.kind == b.kind && a.n == b.n && a.r == b.r && a.c == b.c;
}

struct Expr {
    enum K { INTV, BOOLV, REF, BIN, CMP, ALLDIFF, ATMOST, SUM, IMPLIES } k = INTV;
    long long iv = 0;
    bool bv = false;
    string op;
    std::unique_ptr<Expr> a;
    std::unique_ptr<Expr> b;
    std::unique_ptr<Expr> c;  // third operand for atmost(n, ref, value)

    struct Acc {
        bool isField = false;
        string field;
        vector<std::unique_ptr<Expr>> idx;
    };
    string base;
    vector<Acc> accs;

    static std::unique_ptr<Expr> mkInt(long long v) {
        auto e = std::make_unique<Expr>();
        e->k = INTV;
        e->iv = v;
        return e;
    }
    static std::unique_ptr<Expr> mkBool(bool v) {
        auto e = std::make_unique<Expr>();
        e->k = BOOLV;
        e->bv = v;
        return e;
    }

    std::unique_ptr<Expr> clone() const {
        auto e = std::make_unique<Expr>();
        e->k = k;
        e->iv = iv;
        e->bv = bv;
        e->op = op;
        e->base = base;
        if (a) e->a = a->clone();
        if (b) e->b = b->clone();
        if (c) e->c = c->clone();
        for (const auto& ac : accs) {
            Acc copy;
            copy.isField = ac.isField;
            copy.field = ac.field;
            for (const auto& ix : ac.idx) copy.idx.push_back(ix->clone());
            e->accs.push_back(std::move(copy));
        }
        return e;
    }
};

struct Stmt {
    enum K { LET, FOR, ASSERT, RETURN, VAR, CONSTR } k = LET;
    string name;
    ScalarType lt;
    std::unique_ptr<Expr> value;
    string iter;
    long long lo = 0;
    long long hi = 0;
    TypeExpr vt;
    long long dlo = 0;
    long long dhi = 0;
    std::unique_ptr<Expr> e1;
    vector<std::unique_ptr<Stmt>> body;
};

struct DataDecl {
    string name;
    vector<std::pair<string, TypeExpr>> fields;
};

struct Param {
    string name;
    bool isStruct = false;
    string structName;
    TypeExpr te;
};

struct ExactDecl {
    string name;
    vector<Param> params;
    ScalarType ret;
    vector<std::unique_ptr<Stmt>> body;
};

struct SolveDecl {
    string name;
    vector<Param> params;
    vector<std::unique_ptr<Stmt>> body;
};

struct ExportDecl {
    string name;
    vector<Param> params;
    ScalarType ret;
};

struct Program {
    string module;
    long long versionMajor = 0;
    long long versionMinor = 1;
    bool versionDeclared = false;
    long long memBytes = 0;
    long long steps = 0;
    vector<DataDecl> datas;
    vector<ExactDecl> exacts;
    vector<SolveDecl> solves;
    ExportDecl exportDecl;
};

static const long long kSupportedDnaMajor = 0;
static const long long kSupportedDnaMinor = 1;

// ---------------------------------------------------------------------------
// Parser
// ---------------------------------------------------------------------------

struct Parser {
    vector<Tok> ts;
    size_t i = 0;

    explicit Parser(vector<Tok> t) : ts(std::move(t)) {}

    Tok& cur() { return ts[i]; }
    const Tok& cur() const { return ts[i]; }
    bool at(TK k) const { return ts[i].k == k; }
    bool atAt(const char* w) const { return ts[i].k == T_AT && ts[i].s == w; }
    bool atId(const char* w) const { return ts[i].k == T_IDENT && ts[i].s == w; }

    [[noreturn]] void fail(const string& msg) const {
        if (msg.find("expected ';'") != string::npos) {
            throw std::runtime_error(correctiveError(
                "E007", cur().line,
                "missing ';' - Python-style newline or indentation does not end statements in .dna; terminate statements with ';' and use '{ ... }' blocks"));
        }
        throw std::runtime_error(correctiveError("E099", cur().line, msg));
    }

    void expect(TK k, const char* what) {
        if (!at(k)) fail(string("expected ") + what);
        ++i;
    }
    string ident() {
        if (!at(T_IDENT)) fail("expected identifier");
        return ts[i++].s;
    }
    long long integer() {
        if (!at(T_INT)) fail("expected integer literal");
        return ts[i++].v;
    }

    ScalarType scalarType() {
        if (!at(T_IDENT)) fail("expected scalar type");
        string w = ts[i].s;
        if (w == "bool" || w == "u8" || w == "i32" || w == "i64" || w == "u64") {
            ++i;
            return {w, 0};
        }
        if (w == "exact") {
            ++i;
            expect(T_LT, "'<' after exact");
            long long bits = integer();
            expect(T_GT, "'>'");
            return {w, static_cast<int>(bits)};
        }
        fail("unknown scalar type " + w);
    }

    TypeExpr typeExpr() {
        if (atId("vec") || atId("grid")) {
            bool grid = atId("grid");
            ++i;
            expect(T_LT, "'<'");
            TypeExpr te;
            te.st = scalarType();
            expect(T_COMMA, "','");
            if (grid) {
                te.kind = 2;
                te.r = static_cast<int>(integer());
                expect(T_COMMA, "','");
                te.c = static_cast<int>(integer());
            } else {
                te.kind = 1;
                te.n = static_cast<int>(integer());
            }
            expect(T_GT, "'>'");
            return te;
        }
        TypeExpr te;
        te.st = scalarType();
        return te;
    }

    std::unique_ptr<Expr> arith() {
        auto lhs = term();
        while (at(T_PLUS) || at(T_MINUS) || at(T_STAR) || at(T_SLASH)) {
            TK opTok = ts[i++].k;
            auto rhs = term();
            auto e = std::make_unique<Expr>();
            e->k = Expr::BIN;
            e->op = opTok == T_PLUS ? "+" : opTok == T_MINUS ? "-" : opTok == T_STAR ? "*" : "/";
            e->a = std::move(lhs);
            e->b = std::move(rhs);
            lhs = std::move(e);
        }
        return lhs;
    }

    std::unique_ptr<Expr> term() {
        if (at(T_INT)) return Expr::mkInt(ts[i++].v);
        if (atId("true")) { ++i; return Expr::mkBool(true); }
        if (atId("false")) { ++i; return Expr::mkBool(false); }
        if (atId("alldiff")) {
            ++i;
            expect(T_LP, "'('");
            auto e = std::make_unique<Expr>();
            e->k = Expr::ALLDIFF;
            e->a = refExpr();
            expect(T_RP, "')'");
            return e;
        }
        if (atId("atmost")) {
            ++i;
            expect(T_LP, "'('");
            auto e = std::make_unique<Expr>();
            e->k = Expr::ATMOST;
            e->a = arith();
            expect(T_COMMA, "','");
            e->b = refExpr();
            expect(T_COMMA, "','");
            e->c = arith();
            expect(T_RP, "')'");
            return e;
        }
        if (atId("sum")) {
            ++i;
            expect(T_LP, "'('");
            auto e = std::make_unique<Expr>();
            e->k = Expr::SUM;
            e->a = refExpr();
            expect(T_RP, "')'");
            return e;
        }
        if (atId("implies")) {
            ++i;
            expect(T_LP, "'('");
            auto e = std::make_unique<Expr>();
            e->k = Expr::IMPLIES;
            e->a = expr();
            expect(T_COMMA, "','");
            e->b = expr();
            expect(T_RP, "')'");
            return e;
        }
        if (at(T_LP)) {
            ++i;
            auto inside = expr();
            expect(T_RP, "')'");
            return inside;
        }
        if (at(T_IDENT)) return refExpr();
        fail("bad expression term");
    }

    std::unique_ptr<Expr> refExpr() {
        auto e = std::make_unique<Expr>();
        e->k = Expr::REF;
        e->base = ident();
        while (true) {
            if (at(T_DOT)) {
                ++i;
                Expr::Acc ac;
                ac.isField = true;
                ac.field = ident();
                e->accs.push_back(std::move(ac));
            } else if (at(T_LSQ)) {
                ++i;
                Expr::Acc ac;
                ac.isField = false;
                ac.idx.push_back(arith());
                while (at(T_COMMA)) {
                    ++i;
                    ac.idx.push_back(arith());
                }
                expect(T_RSQ, "']'");
                e->accs.push_back(std::move(ac));
            } else {
                break;
            }
        }
        return e;
    }

    std::unique_ptr<Expr> expr() {
        auto lhs = arith();
        if (at(T_EQ) || at(T_NE) || at(T_LE) || at(T_GE) || at(T_LT) || at(T_GT)) {
            TK k = ts[i++].k;
            auto rhs = arith();
            auto e = std::make_unique<Expr>();
            e->k = Expr::CMP;
            e->op = k == T_EQ ? "==" : k == T_NE ? "!=" : k == T_LE ? "<=" : k == T_GE ? ">=" : k == T_LT ? "<" : ">";
            e->a = std::move(lhs);
            e->b = std::move(rhs);
            return e;
        }
        return lhs;
    }

    Param param() {
        Param p;
        p.name = ident();
        expect(T_COLON, "':'");
        if (atId("vec") || atId("grid") || atId("bool") || atId("u8") || atId("i32") ||
            atId("i64") || atId("u64") || atId("exact")) {
            p.te = typeExpr();
        } else {
            p.isStruct = true;
            p.structName = ident();
        }
        return p;
    }

    vector<Param> params() {
        vector<Param> out;
        if (at(T_RP)) return out;
        out.push_back(param());
        while (at(T_COMMA)) {
            ++i;
            out.push_back(param());
        }
        return out;
    }

    std::unique_ptr<Stmt> stmt(bool inSolve) {
        auto s = std::make_unique<Stmt>();
        if (atId("let")) {
            ++i;
            s->k = Stmt::LET;
            s->name = ident();
            expect(T_COLON, "':'");
            s->lt = scalarType();
            expect(T_ASSIGN, "'='");
            s->value = expr();
            expect(T_SEMI, "';'");
            return s;
        }
        if (atId("for")) {
            ++i;
            s->k = Stmt::FOR;
            s->iter = ident();
            if (!atId("in")) fail("expected 'in'");
            ++i;
            s->lo = integer();
            expect(T_DOTDOT, "'..'");
            s->hi = integer();
            expect(T_LB, "'{'");
            while (!at(T_RB)) s->body.push_back(stmt(inSolve));
            ++i;
            return s;
        }
        if (!inSolve && atId("assert")) {
            ++i;
            s->k = Stmt::ASSERT;
            s->e1 = expr();
            expect(T_SEMI, "';'");
            return s;
        }
        if (!inSolve && atId("return")) {
            ++i;
            s->k = Stmt::RETURN;
            s->e1 = expr();
            expect(T_SEMI, "';'");
            return s;
        }
        if (inSolve && atId("var")) {
            ++i;
            s->k = Stmt::VAR;
            s->name = ident();
            expect(T_COLON, "':'");
            s->vt = typeExpr();
            if (!atId("domain")) fail("expected 'domain'");
            ++i;
            s->dlo = integer();
            expect(T_DOTDOT, "'..'");
            s->dhi = integer();
            expect(T_SEMI, "';'");
            return s;
        }
        if (inSolve) {
            s->k = Stmt::CONSTR;
            s->e1 = expr();
            expect(T_SEMI, "';'");
            return s;
        }
        fail("unknown statement");
    }

    void versionDecl(Program& pg) {
        const int versionLine = cur().line;
        auto badVersion = [&](const string& msg) {
            throw std::runtime_error(correctiveError("E009", versionLine, msg));
        };
        if (versionLine != 1) {
            badVersion("@dna version declaration must be the first declaration on physical line 1 when present");
        }
        ++i;
        if (!at(T_INT) || cur().line != versionLine) {
            badVersion("@dna version declaration must be complete on line 1 as '@dna MAJOR.MINOR;'");
        }
        pg.versionMajor = integer();
        if (!at(T_DOT) || cur().line != versionLine) {
            badVersion("@dna version requires a single '.' separator as '@dna MAJOR.MINOR;'");
        }
        ++i;
        if (!at(T_INT) || cur().line != versionLine) {
            badVersion("@dna version requires a minor integer as '@dna MAJOR.MINOR;'");
        }
        pg.versionMinor = integer();
        if (!at(T_SEMI) || cur().line != versionLine) {
            badVersion("@dna version declaration must end with ';' on line 1");
        }
        ++i;
        pg.versionDeclared = true;
    }

    Program parse() {
        Program pg;
        if (atAt("dna")) versionDecl(pg);
        if (!atAt("module")) fail("program must start with @module");
        ++i;
        pg.module = ident();
        expect(T_SEMI, "';'");

        if (!atAt("budget")) fail("expected @budget after @module");
        ++i;
        expect(T_LP, "'('");
        if (!atId("mem")) fail("expected mem in @budget");
        ++i;
        expect(T_ASSIGN, "'='");
        long long mem = integer();
        if (atId("KB")) {
            ++i;
            mem *= 1024;
        } else if (atId("MB")) {
            ++i;
            mem *= 1024 * 1024;
        } else {
            fail("mem size requires KB or MB suffix");
        }
        pg.memBytes = mem;
        expect(T_COMMA, "','");
        if (!atId("steps")) fail("expected steps in @budget");
        ++i;
        expect(T_ASSIGN, "'='");
        pg.steps = integer();
        expect(T_RP, "')'");
        expect(T_SEMI, "';'");

        while (atAt("data")) {
            ++i;
            DataDecl d;
            d.name = ident();
            expect(T_LB, "'{'");
            while (!at(T_RB)) {
                string field = ident();
                expect(T_COLON, "':'");
                TypeExpr te = typeExpr();
                expect(T_SEMI, "';'");
                d.fields.push_back({field, te});
            }
            ++i;
            pg.datas.push_back(d);
        }

        while (atAt("exact") || atAt("solve")) {
            if (atAt("exact")) {
                ++i;
                ExactDecl x;
                x.name = ident();
                expect(T_LP, "'('");
                x.params = params();
                expect(T_RP, "')'");
                expect(T_ARROW, "'->'");
                x.ret = scalarType();
                expect(T_LB, "'{'");
                while (!at(T_RB)) x.body.push_back(stmt(false));
                ++i;
                pg.exacts.push_back(std::move(x));
            } else {
                ++i;
                SolveDecl x;
                x.name = ident();
                expect(T_LP, "'('");
                x.params = params();
                expect(T_RP, "')'");
                expect(T_LB, "'{'");
                while (!at(T_RB)) x.body.push_back(stmt(true));
                ++i;
                pg.solves.push_back(std::move(x));
            }
        }

        if (!atAt("export")) fail("missing terminal @export");
        ++i;
        if (!atId("c_abi")) fail("only c_abi export is supported");
        ++i;
        pg.exportDecl.name = ident();
        expect(T_LP, "'('");
        pg.exportDecl.params = params();
        expect(T_RP, "')'");
        expect(T_ARROW, "'->'");
        pg.exportDecl.ret = scalarType();
        expect(T_SEMI, "';'");
        if (!at(T_EOF)) fail("unexpected input after @export");
        return pg;
    }
};

// ---------------------------------------------------------------------------
// Validation / static checking
// ---------------------------------------------------------------------------

static long long alignUp(long long x, long long a) {
    return (x + a - 1) / a * a;
}

static void validateScalar(const ScalarType& st, const string& where) {
    if (st.name == "exact" && (st.bits < 1 || st.bits > 64)) {
        throw std::runtime_error(where + ": exact<W> prototype width must be 1..64");
    }
}

static void validateType(const TypeExpr& te, const string& where) {
    validateScalar(te.st, where);
    if (te.kind == 1 && te.n <= 0) throw std::runtime_error(where + ": vec extent must be positive");
    if (te.kind == 2 && (te.r <= 0 || te.c <= 0)) throw std::runtime_error(where + ": grid extents must be positive");
    if (te.count() <= 0 || te.count() > 1000000) throw std::runtime_error(where + ": unreasonable collection extent");
}

enum class ValCat { NUMERIC, BOOL };

struct ValidationEnv {
    vector<std::map<string, TypeExpr>> scopes;
    std::map<string, ScalarType> scalarParams;
    std::map<string, const DataDecl*> structParams;

    ValidationEnv() { scopes.emplace_back(); }

    void push() { scopes.emplace_back(); }
    void pop() { scopes.pop_back(); }

    void addLocal(const string& name, const TypeExpr& te, const string& where) {
        if (scopes.back().count(name)) throw std::runtime_error(where + ": duplicate local name " + name);
        if (scalarParams.count(name) || structParams.count(name)) {
            throw std::runtime_error(where + ": local name shadows parameter " + name);
        }
        // v0.1.1: shadowing an outer-scope local is rejected outright.  The
        // backends disagree on shadowing semantics (Rust: RHS binds the outer
        // variable; C++: the declarator is in scope inside its own initializer,
        // which is undefined behavior), so the only honest portable semantics
        // is no shadowing at all.  Loop-carried state is a planned v0.2
        // primitive; until then a fresh name is always available.
        for (size_t depth = 0; depth + 1 < scopes.size(); ++depth) {
            if (scopes[depth].count(name)) {
                throw std::runtime_error(where + ": local name " + name +
                    " shadows an outer-scope binding - shadowing is not valid in .dna v0.1; "
                    "choose a fresh name (loop-carried state is a planned v0.2 primitive)");
            }
        }
        scopes.back()[name] = te;
    }

    const TypeExpr* findLocal(const string& name) const {
        for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
            auto found = it->find(name);
            if (found != it->end()) return &found->second;
        }
        return nullptr;
    }
};

struct RefInfo {
    bool aggregate = false;
    bool solveVar = false;
    bool dataField = false;
    TypeExpr objectType;
    ScalarType scalar;
};

struct Validator {
    const Program& pg;
    std::map<string, const DataDecl*> dataByName;

    explicit Validator(const Program& p) : pg(p) {
        for (const auto& d : pg.datas) dataByName[d.name] = &d;
    }

    static bool numeric(const ScalarType& st) { return !st.isBool(); }

    RefInfo resolveRef(const Expr* e, ValidationEnv& env, bool solveMode, const string& where) {
        if (e->k != Expr::REF) throw std::runtime_error(where + ": internal error: aggregate target is not a reference");
        RefInfo out;

        if (const TypeExpr* local = env.findLocal(e->base)) {
            out.objectType = *local;
            out.solveVar = solveMode;
            if (local->kind == 0) {
                if (!e->accs.empty()) throw std::runtime_error(where + ": scalar reference " + e->base + " cannot be indexed");
                out.scalar = local->st;
                return out;
            }
            if (e->accs.empty()) {
                out.aggregate = true;
                out.scalar = local->st;
                return out;
            }
            if (e->accs.size() != 1 || e->accs[0].isField) throw std::runtime_error(where + ": bad indexes for " + e->base);
            size_t want = local->kind == 1 ? 1u : 2u;
            if (e->accs[0].idx.size() != want) throw std::runtime_error(where + ": wrong index arity for " + e->base);
            out.scalar = local->st;
            return out;
        }

        auto sp = env.scalarParams.find(e->base);
        if (sp != env.scalarParams.end()) {
            if (!e->accs.empty()) throw std::runtime_error(where + ": scalar parameter cannot be indexed");
            out.scalar = sp->second;
            return out;
        }

        auto stp = env.structParams.find(e->base);
        if (stp != env.structParams.end()) {
            if (e->accs.empty() || !e->accs[0].isField) {
                throw std::runtime_error(where + ": struct parameter " + e->base + " requires a field access");
            }
            const DataDecl* dd = stp->second;
            const TypeExpr* ft = nullptr;
            for (const auto& f : dd->fields) {
                if (f.first == e->accs[0].field) {
                    ft = &f.second;
                    break;
                }
            }
            if (!ft) throw std::runtime_error(where + ": unknown field " + e->accs[0].field + " on " + dd->name);
            out.dataField = true;
            out.objectType = *ft;
            if (ft->kind == 0) {
                if (e->accs.size() != 1) throw std::runtime_error(where + ": scalar field cannot be indexed");
                out.scalar = ft->st;
                return out;
            }
            if (e->accs.size() == 1) {
                out.aggregate = true;
                out.scalar = ft->st;
                return out;
            }
            if (e->accs.size() != 2 || e->accs[1].isField) throw std::runtime_error(where + ": bad array field access");
            size_t want = ft->kind == 1 ? 1u : 2u;
            if (e->accs[1].idx.size() != want) throw std::runtime_error(where + ": wrong array field index arity");
            out.scalar = ft->st;
            return out;
        }

        throw std::runtime_error(where + ": unknown reference base " + e->base);
    }

    ValCat infer(const Expr* e, ValidationEnv& env, bool solveMode, bool allowAggregate, const string& where) {
        switch (e->k) {
            case Expr::INTV:
                return ValCat::NUMERIC;
            case Expr::BOOLV:
                return ValCat::BOOL;
            case Expr::BIN: {
                ValCat l = infer(e->a.get(), env, solveMode, false, where);
                ValCat r = infer(e->b.get(), env, solveMode, false, where);
                if (l != ValCat::NUMERIC || r != ValCat::NUMERIC) {
                    throw std::runtime_error(where + ": arithmetic operands must be numeric");
                }
                return ValCat::NUMERIC;
            }
            case Expr::CMP: {
                ValCat l = infer(e->a.get(), env, solveMode, false, where);
                ValCat r = infer(e->b.get(), env, solveMode, false, where);
                if (l != r) throw std::runtime_error(where + ": comparison of Boolean with numeric value is rejected");
                if (e->op != "==" && e->op != "!=" && l != ValCat::NUMERIC) {
                    throw std::runtime_error(where + ": ordered comparison requires numeric operands");
                }
                return ValCat::BOOL;
            }
            case Expr::IMPLIES: {
                ValCat l = infer(e->a.get(), env, solveMode, false, where);
                ValCat r = infer(e->b.get(), env, solveMode, false, where);
                if (l != ValCat::BOOL || r != ValCat::BOOL) {
                    throw std::runtime_error(where + ": implies operands must be Boolean expressions");
                }
                return ValCat::BOOL;
            }
            case Expr::ALLDIFF: {
                checkAggregateTarget(e->a.get(), env, solveMode, where);
                return ValCat::BOOL;
            }
            case Expr::SUM: {
                RefInfo ri = checkAggregateTarget(e->a.get(), env, solveMode, where);
                if (ri.scalar.isBool()) throw std::runtime_error(where + ": sum target must be numeric");
                return ValCat::NUMERIC;
            }
            case Expr::ATMOST: {
                ValCat ncat = infer(e->a.get(), env, solveMode, false, where);
                RefInfo ri = checkAggregateTarget(e->b.get(), env, solveMode, where);
                ValCat vcat = infer(e->c.get(), env, solveMode, false, where);
                if (ncat != ValCat::NUMERIC || vcat != ValCat::NUMERIC || ri.scalar.isBool()) {
                    throw std::runtime_error(where + ": atmost count, target, and value must be numeric");
                }
                return ValCat::BOOL;
            }
            case Expr::REF: {
                RefInfo ri = resolveRef(e, env, solveMode, where);
                if (ri.aggregate && !allowAggregate) {
                    throw std::runtime_error(where + ": whole-array reference is only valid as an aggregate primitive argument");
                }
                for (const auto& ac : e->accs) {
                    for (const auto& ix : ac.idx) {
                        if (infer(ix.get(), env, solveMode, false, where) != ValCat::NUMERIC) {
                            throw std::runtime_error(where + ": array indexes must be numeric");
                        }
                    }
                }
                return ri.scalar.isBool() ? ValCat::BOOL : ValCat::NUMERIC;
            }
        }
        throw std::runtime_error(where + ": unknown expression kind");
    }

    RefInfo checkAggregateTarget(const Expr* e, ValidationEnv& env, bool solveMode, const string& where) {
        if (!e || e->k != Expr::REF) throw std::runtime_error(where + ": aggregate primitive target must be a reference");
        RefInfo ri = resolveRef(e, env, solveMode, where);
        for (const auto& ac : e->accs) {
            for (const auto& ix : ac.idx) {
                if (infer(ix.get(), env, solveMode, false, where) != ValCat::NUMERIC) {
                    throw std::runtime_error(where + ": array indexes must be numeric");
                }
            }
        }
        return ri;
    }

    void bindParams(ValidationEnv& env, const vector<Param>& ps, const string& where) {
        std::set<string> names;
        for (const auto& p : ps) {
            if (!names.insert(p.name).second) throw std::runtime_error(where + ": duplicate parameter " + p.name);
            if (p.isStruct) {
                auto it = dataByName.find(p.structName);
                if (it == dataByName.end()) throw std::runtime_error(where + ": unknown data struct " + p.structName);
                env.structParams[p.name] = it->second;
            } else {
                validateType(p.te, where + " parameter " + p.name);
                if (p.te.kind != 0) {
                    throw std::runtime_error(where + ": direct vec/grid parameters are not implemented in v0.1; wrap them in @data");
                }
                env.scalarParams[p.name] = p.te.st;
            }
        }
    }

    void validateExactBody(const vector<std::unique_ptr<Stmt>>& ss, ValidationEnv& env,
                           const ScalarType& ret, int& returns, const string& where) {
        bool terminated = false;
        for (const auto& s : ss) {
            if (terminated) throw std::runtime_error(where + ": unreachable statement after return");
            string sw = where + " statement " + s->name;
            switch (s->k) {
                case Stmt::LET: {
                    validateScalar(s->lt, sw);
                    ValCat cat = infer(s->value.get(), env, false, false, sw);
                    if ((cat == ValCat::BOOL) != s->lt.isBool()) {
                        throw std::runtime_error(sw + ": let type category does not match expression");
                    }
                    TypeExpr te;
                    te.st = s->lt;
                    env.addLocal(s->name, te, sw);
                    break;
                }
                case Stmt::FOR: {
                    if (s->lo < 0 || s->hi < s->lo) throw std::runtime_error(sw + ": invalid for range");
                    env.push();
                    TypeExpr it;
                    it.st = {"i64", 0};
                    env.addLocal(s->iter, it, sw);
                    validateExactBody(s->body, env, ret, returns, where + " for-body");
                    env.pop();
                    break;
                }
                case Stmt::ASSERT:
                    infer(s->e1.get(), env, false, false, sw);
                    break;
                case Stmt::RETURN: {
                    ValCat cat = infer(s->e1.get(), env, false, false, sw);
                    if ((cat == ValCat::BOOL) != ret.isBool()) {
                        throw std::runtime_error(sw + ": return type category mismatch");
                    }
                    ++returns;
                    break;
                }
                default:
                    throw std::runtime_error(sw + ": statement is not valid in @exact");
            }
            if (s->k == Stmt::RETURN) terminated = true;
        }
    }

    void validateSolveBody(const vector<std::unique_ptr<Stmt>>& ss, ValidationEnv& env, const string& where) {
        for (const auto& s : ss) {
            string sw = where + " statement " + s->name;
            switch (s->k) {
                case Stmt::VAR: {
                    validateType(s->vt, sw);
                    if (s->dlo > s->dhi) throw std::runtime_error(sw + ": empty variable domain");
                    if (s->dlo < INT32_MIN || s->dhi > INT32_MAX) throw std::runtime_error(sw + ": v0.1 domains must fit i32");
                    env.addLocal(s->name, s->vt, sw);
                    break;
                }
                case Stmt::LET: {
                    validateScalar(s->lt, sw);
                    ValCat cat = infer(s->value.get(), env, true, false, sw);
                    if ((cat == ValCat::BOOL) != s->lt.isBool()) {
                        throw std::runtime_error(sw + ": let type category does not match expression");
                    }
                    TypeExpr te;
                    te.st = s->lt;
                    env.addLocal(s->name, te, sw);
                    break;
                }
                case Stmt::FOR: {
                    if (s->lo < 0 || s->hi < s->lo) throw std::runtime_error(sw + ": invalid for range");
                    env.push();
                    TypeExpr it;
                    it.st = {"i64", 0};
                    env.addLocal(s->iter, it, sw);
                    validateSolveBody(s->body, env, where + " for-body");
                    env.pop();
                    break;
                }
                case Stmt::CONSTR: {
                    ValCat cat = infer(s->e1.get(), env, true, false, sw);
                    if (cat != ValCat::BOOL) throw std::runtime_error(sw + ": solve constraint must be Boolean");
                    break;
                }
                default:
                    throw std::runtime_error(sw + ": statement is not valid in @solve");
            }
        }
    }

    void validate() {
        if (pg.versionDeclared && (pg.versionMajor != kSupportedDnaMajor || pg.versionMinor != kSupportedDnaMinor)) {
            throw std::runtime_error(correctiveError(
                "E010", 1,
                "unsupported @dna version " + std::to_string(pg.versionMajor) + "." + std::to_string(pg.versionMinor) +
                    " - this dnac implements DNA-IR 0.1; use '@dna 0.1;' or omit the optional declaration"));
        }
        if (pg.module.empty()) throw std::runtime_error("empty module name");
        if (pg.memBytes <= 0) throw std::runtime_error("@budget mem must be positive");
        if (pg.steps <= 0) throw std::runtime_error("@budget steps must be positive");

        std::set<string> names;
        for (const auto& d : pg.datas) {
            if (!names.insert("data:" + d.name).second) throw std::runtime_error("duplicate @data " + d.name);
            std::set<string> fields;
            for (const auto& f : d.fields) {
                if (!fields.insert(f.first).second) throw std::runtime_error("duplicate field " + f.first + " in " + d.name);
                validateType(f.second, "field " + d.name + "." + f.first);
            }
        }

        std::set<string> exactNames;
        for (const auto& x : pg.exacts) {
            if (!exactNames.insert(x.name).second) throw std::runtime_error("duplicate @exact " + x.name);
            validateScalar(x.ret, "@exact " + x.name);
            ValidationEnv env;
            bindParams(env, x.params, "@exact " + x.name);
            int returns = 0;
            validateExactBody(x.body, env, x.ret, returns, "@exact " + x.name);
            if (returns == 0) throw std::runtime_error("@exact " + x.name + " has no return statement");
        }

        if (pg.solves.size() > 1) {
            throw std::runtime_error("v0.1 prototype supports at most one @solve block per module");
        }
        for (const auto& s : pg.solves) {
            ValidationEnv env;
            bindParams(env, s.params, "@solve " + s.name);
            validateSolveBody(s.body, env, "@solve " + s.name);
        }

        const ExactDecl* exactTarget = nullptr;
        const SolveDecl* solveTarget = nullptr;
        for (const auto& x : pg.exacts) if (x.name == pg.exportDecl.name) exactTarget = &x;
        for (const auto& s : pg.solves) if (s.name == pg.exportDecl.name) solveTarget = &s;
        if ((exactTarget == nullptr) == (solveTarget == nullptr)) {
            throw std::runtime_error("@export must name exactly one declared @exact or @solve function");
        }

        auto paramsEqual = [](const vector<Param>& a, const vector<Param>& b) {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i) {
                if (a[i].name != b[i].name || a[i].isStruct != b[i].isStruct) return false;
                if (a[i].isStruct) {
                    if (a[i].structName != b[i].structName) return false;
                } else if (!sameType(a[i].te, b[i].te)) {
                    return false;
                }
            }
            return true;
        };

        if (exactTarget) {
            validateScalar(pg.exportDecl.ret, "@export return");
            const bool retCompatible = sameScalar(exactTarget->ret, pg.exportDecl.ret) ||
                (exactTarget->ret.name == "exact" && exactTarget->ret.bits <= 64 && pg.exportDecl.ret.name == "i64");
            if (!paramsEqual(exactTarget->params, pg.exportDecl.params) || !retCompatible) {
                throw std::runtime_error("@export signature does not match @exact " + exactTarget->name);
            }
        } else {
            if (!paramsEqual(solveTarget->params, pg.exportDecl.params) || pg.exportDecl.ret.name != "i32") {
                throw std::runtime_error("@export signature for @solve must repeat solve parameters and return i32 status");
            }
        }
    }
};

// ---------------------------------------------------------------------------
// Solve flattening (compile-time loop unrolling and let inlining)
// ---------------------------------------------------------------------------

struct VarInfo {
    string name;
    TypeExpr te;
    long long dlo = 0;
    long long dhi = 0;
    int base = 0;
    int count() const { return static_cast<int>(te.count()); }
};

struct FlatConstraint {
    Expr* root = nullptr;
    std::set<int> deps;
    int maxdep = -1;
};

struct SolveFlat {
    vector<VarInfo> vars;
    int nvars = 0;
    vector<long long> lo;
    vector<long long> hi;
    vector<std::unique_ptr<Expr>> pool;
    vector<FlatConstraint> constraints;
    std::map<string, VarInfo> byName;
};

struct Flattener {
    using LoopEnv = std::map<string, long long>;
    using LetEnv = std::map<string, const Expr*>;

    SolveFlat sf;

    std::unique_ptr<Expr> substClone(const Expr* e, const LoopEnv& loopEnv, const LetEnv& letEnv) {
        if (!e) return nullptr;
        if (e->k == Expr::REF && e->accs.empty()) {
            auto lv = loopEnv.find(e->base);
            if (lv != loopEnv.end()) return Expr::mkInt(lv->second);
            auto le = letEnv.find(e->base);
            if (le != letEnv.end()) return substClone(le->second, loopEnv, letEnv);
        }
        auto out = std::make_unique<Expr>();
        out->k = e->k;
        out->iv = e->iv;
        out->bv = e->bv;
        out->op = e->op;
        out->base = e->base;
        if (e->a) out->a = substClone(e->a.get(), loopEnv, letEnv);
        if (e->b) out->b = substClone(e->b.get(), loopEnv, letEnv);
        if (e->c) out->c = substClone(e->c.get(), loopEnv, letEnv);
        for (const auto& ac : e->accs) {
            Expr::Acc copy;
            copy.isField = ac.isField;
            copy.field = ac.field;
            for (const auto& ix : ac.idx) copy.idx.push_back(substClone(ix.get(), loopEnv, letEnv));
            out->accs.push_back(std::move(copy));
        }
        return out;
    }

    void flattenStmts(const vector<std::unique_ptr<Stmt>>& ss, LoopEnv loopEnv, LetEnv letEnv) {
        for (const auto& s : ss) {
            switch (s->k) {
                case Stmt::VAR: {
                    if (sf.byName.count(s->name)) throw std::runtime_error("duplicate solve variable after unrolling: " + s->name);
                    VarInfo vi;
                    vi.name = s->name;
                    vi.te = s->vt;
                    vi.dlo = s->dlo;
                    vi.dhi = s->dhi;
                    vi.base = sf.nvars;
                    sf.nvars += vi.count();
                    sf.byName[s->name] = vi;
                    sf.vars.push_back(vi);
                    for (int q = 0; q < vi.count(); ++q) {
                        sf.lo.push_back(vi.dlo);
                        sf.hi.push_back(vi.dhi);
                    }
                    break;
                }
                case Stmt::LET: {
                    auto v = substClone(s->value.get(), loopEnv, letEnv);
                    const Expr* raw = v.get();
                    sf.pool.push_back(std::move(v));
                    letEnv[s->name] = raw;
                    break;
                }
                case Stmt::FOR: {
                    for (long long x = s->lo; x < s->hi; ++x) {
                        LoopEnv childLoop = loopEnv;
                        childLoop[s->iter] = x;
                        flattenStmts(s->body, childLoop, letEnv);
                    }
                    break;
                }
                case Stmt::CONSTR: {
                    auto cexpr = substClone(s->e1.get(), loopEnv, letEnv);
                    FlatConstraint fc;
                    fc.root = cexpr.get();
                    sf.pool.push_back(std::move(cexpr));
                    sf.constraints.push_back(fc);
                    break;
                }
                default:
                    break;
            }
        }
    }

    static int staticFlat(const VarInfo& vi, const vector<Expr::Acc>& accs) {
        if (vi.te.kind == 0) return vi.base;
        if (accs.empty()) return -1;
        const Expr::Acc& ac = accs[0];
        if (ac.isField) return -1;
        if (vi.te.kind == 1 && ac.idx.size() == 1 && ac.idx[0]->k == Expr::INTV) {
            return vi.base + static_cast<int>(ac.idx[0]->iv);
        }
        if (vi.te.kind == 2 && ac.idx.size() == 2 && ac.idx[0]->k == Expr::INTV && ac.idx[1]->k == Expr::INTV) {
            return vi.base + static_cast<int>(ac.idx[0]->iv) * vi.te.c + static_cast<int>(ac.idx[1]->iv);
        }
        return -1;
    }

    void depsOf(const Expr* e, std::set<int>& out) const {
        if (!e) return;
        if (e->k == Expr::REF && sf.byName.count(e->base)) {
            const VarInfo& vi = sf.byName.at(e->base);
            if (e->accs.empty()) {
                for (int q = 0; q < vi.count(); ++q) out.insert(vi.base + q);
            } else {
                int flat = staticFlat(vi, e->accs);
                if (flat >= 0) out.insert(flat);
                else for (int q = 0; q < vi.count(); ++q) out.insert(vi.base + q);
            }
        }
        if (e->a) depsOf(e->a.get(), out);
        if (e->b) depsOf(e->b.get(), out);
        if (e->c) depsOf(e->c.get(), out);
        for (const auto& ac : e->accs) {
            for (const auto& ix : ac.idx) depsOf(ix.get(), out);
        }
    }

    void finalizeDeps() {
        for (auto& fc : sf.constraints) {
            depsOf(fc.root, fc.deps);
            fc.maxdep = fc.deps.empty() ? -1 : *fc.deps.rbegin();
        }
    }
};

// ---------------------------------------------------------------------------
// Budget estimation
// ---------------------------------------------------------------------------

static long long dataStructBytes(const DataDecl& d) {
    long long off = 0;
    long long maxAlign = 1;
    for (const auto& f : d.fields) {
        int a = f.second.align();
        maxAlign = std::max<long long>(maxAlign, a);
        off = alignUp(off, a);
        off += f.second.bytes();
    }
    off = alignUp(off, maxAlign);
    return alignUp(off, 64);  // public structs are alignas(64)
}

struct BudgetReport {
    long long dataBytes = 0;
    long long arenaBytes = 0;
    long long varTableBytes = 0;
    long long scheduleBytes = 0;
    long long stackBytes = 0;
    long long fixedBytes = 8192;
    long long total = 0;
    int nvars = 0;
    int nconstraints = 0;
    long long exactStepsMax = 0;
};

// v0.1.1: compile-time exact step accounting.  @exact code has no function
// calls, no recursion, no while loops, and every for range is a pair of
// integer literals, so its worst-case step count is exactly computable before
// code generation.  Cost model (documented in the spec): 1 step per executed
// statement; a for loop costs (hi - lo) * (1 + body cost), the extra 1 per
// iteration charging the loop control itself.  Saturating arithmetic keeps
// adversarial nested ranges from overflowing the estimate.
static long long stepsSatCap() { return (std::numeric_limits<long long>::max)() / 4; }

static long long stepsAdd(long long a, long long b) {
    const long long cap = stepsSatCap();
    if (a >= cap || b >= cap || a > cap - b) return cap;
    return a + b;
}

static long long stepsMul(long long a, long long b) {
    const long long cap = stepsSatCap();
    if (a >= cap || b >= cap) return cap;
    if (a != 0 && b > cap / a) return cap;
    return a * b;
}

static long long exactBodySteps(const vector<std::unique_ptr<Stmt>>& ss) {
    long long total = 0;
    for (const auto& s : ss) {
        switch (s->k) {
            case Stmt::LET:
            case Stmt::ASSERT:
            case Stmt::RETURN:
                total = stepsAdd(total, 1);
                break;
            case Stmt::FOR: {
                const long long iters = static_cast<long long>(s->hi) - static_cast<long long>(s->lo);
                const long long bodyCost = stepsAdd(1, exactBodySteps(s->body));
                total = stepsAdd(total, stepsMul(iters, bodyCost));
                break;
            }
            default:
                break;
        }
    }
    return total;
}

static BudgetReport estimateBudget(const Program& pg, const SolveFlat& sf) {
    BudgetReport br;
    for (const auto& d : pg.datas) br.dataBytes += dataStructBytes(d);
    br.nvars = sf.nvars;
    br.nconstraints = static_cast<int>(sf.constraints.size());

    // Mirror the generated DnaArena layout instead of using a token padding
    // constant. Generated ctx fields are pointer-sized slots in v0.1 (or one
    // i32 unused field for exact-only modules), followed by i64 steps, the
    // i32 assignment array, and a fixed scratch region.
    long long ctxBytes = 4;
    long long ctxAlign = 4;
    if (!pg.solves.empty()) {
        ctxBytes = static_cast<long long>(pg.solves[0].params.size()) * 8;
        if (ctxBytes == 0) ctxBytes = 4;
        ctxAlign = ctxBytes == 4 ? 4 : 8;
    }
    long long off = 0;
    off = alignUp(off, ctxAlign) + ctxBytes;
    off = alignUp(off, 8) + 8;  // steps
    off = alignUp(off, 4) + static_cast<long long>(std::max(1, sf.nvars)) * 4;
    off += 1024;  // fixed scratch region emitted in DnaArena
    br.arenaBytes = alignUp(off, 64);

    br.varTableBytes = static_cast<long long>(sf.nvars) * 8;
    br.scheduleBytes = static_cast<long long>(sf.constraints.size()) * 32;
    br.stackBytes = static_cast<long long>(sf.nvars) * 64;
    for (const auto& ex : pg.exacts) {
        br.exactStepsMax = std::max(br.exactStepsMax, exactBodySteps(ex.body));
    }
    br.total = br.dataBytes + br.arenaBytes + br.varTableBytes + br.scheduleBytes + br.stackBytes + br.fixedBytes;
    return br;
}

// ---------------------------------------------------------------------------
// Shared emission helpers
// ---------------------------------------------------------------------------

static string cppScalar(const ScalarType& st) {
    if (st.name == "bool" || st.name == "u8") return "uint8_t";
    if (st.name == "i32") return "int32_t";
    if (st.name == "i64") return "int64_t";
    if (st.name == "u64") return "uint64_t";
    return "int64_t";  // exact<W<=64> narrowing, documented
}

static string rustScalar(const ScalarType& st) {
    if (st.name == "bool" || st.name == "u8") return "u8";
    if (st.name == "i32") return "i32";
    if (st.name == "i64") return "i64";
    if (st.name == "u64") return "u64";
    return "i64";
}

struct AggInfo {
    bool valid = false;
    bool isSolve = false;
    bool single = false;
    long long count = 0;
    int solveBase = 0;
    int solveSlot = 0;
    string dataPrefix;
    string dataField;
    string singleAccess;
};

struct CppEmitter {
    const Program& pg;
    const SolveFlat& sf;
    std::map<string, const DataDecl*> dataByName;
    std::map<string, string> structOfParam;
    std::set<string> scalarParams;
    std::set<string> localScalars;
    bool exactMode = false;
    bool solveMode = false;
    mutable int uid = 0;

    CppEmitter(const Program& p, const SolveFlat& s) : pg(p), sf(s) {
        for (const auto& d : pg.datas) dataByName[d.name] = &d;
    }

    string fresh(const string& stem) const {
        return stem + "_" + std::to_string(uid++);
    }

    string asgnExpr(const string& idx) const {
        return "static_cast<int64_t>(dna_arena.asgn[" + idx + "])";
    }

    string solveRef(const Expr* e, const VarInfo& vi) {
        int flat = Flattener::staticFlat(vi, e->accs);
        if (flat >= 0) return asgnExpr(std::to_string(flat));
        if (vi.te.kind == 1 && !e->accs.empty() && e->accs[0].idx.size() == 1) {
            return asgnExpr(std::to_string(vi.base) + " + static_cast<int>(" + ex(e->accs[0].idx[0].get()) + ")");
        }
        if (vi.te.kind == 2 && !e->accs.empty() && e->accs[0].idx.size() == 2) {
            return asgnExpr(std::to_string(vi.base) + " + static_cast<int>((" + ex(e->accs[0].idx[0].get()) + ") * " +
                            std::to_string(vi.te.c) + " + (" + ex(e->accs[0].idx[1].get()) + "))");
        }
        throw std::runtime_error("unsupported solve variable reference shape");
    }

    string dataAccessPrefix(const string& base) const {
        if (exactMode) return base + "->";
        return "dna_arena.ctx." + base + "->";
    }

    const TypeExpr* fieldType(const string& base, const string& field) const {
        auto sit = structOfParam.find(base);
        if (sit == structOfParam.end()) return nullptr;
        auto dit = dataByName.find(sit->second);
        if (dit == dataByName.end()) return nullptr;
        for (const auto& f : dit->second->fields) {
            if (f.first == field) return &f.second;
        }
        return nullptr;
    }

    string dataRef(const Expr* e) {
        if (e->accs.empty() || !e->accs[0].isField) throw std::runtime_error("bad data reference");
        const TypeExpr* ft = fieldType(e->base, e->accs[0].field);
        if (!ft) throw std::runtime_error("unknown data field reference");
        string prefix = dataAccessPrefix(e->base) + e->accs[0].field;
        if (ft->kind == 0) {
            if (e->accs.size() != 1) throw std::runtime_error("scalar data field cannot be indexed");
            return "static_cast<int64_t>(" + prefix + ")";
        }
        if (e->accs.size() != 2 || e->accs[1].isField) throw std::runtime_error("array data field requires an index");
        const auto& ac = e->accs[1];
        string idx;
        if (ft->kind == 1) {
            idx = ex(ac.idx[0].get());
        } else {
            idx = "(" + ex(ac.idx[0].get()) + ") * " + std::to_string(ft->c) + " + (" + ex(ac.idx[1].get()) + ")";
        }
        return "static_cast<int64_t>(" + prefix + "[static_cast<size_t>(" + idx + ")])";
    }

    string refAcc(const Expr* e) {
        auto vit = sf.byName.find(e->base);
        if (solveMode && vit != sf.byName.end()) return solveRef(e, vit->second);

        if (e->accs.empty()) {
            if (exactMode && localScalars.count(e->base)) return "static_cast<int64_t>(" + e->base + ")";
            if (scalarParams.count(e->base)) {
                if (exactMode) return "static_cast<int64_t>(" + e->base + ")";
                return "static_cast<int64_t>(dna_arena.ctx." + e->base + ")";
            }
        }
        if (structOfParam.count(e->base)) return dataRef(e);
        throw std::runtime_error("unknown reference base during C++ emission: " + e->base);
    }

    AggInfo aggregate(const Expr* e) {
        if (!e || e->k != Expr::REF) throw std::runtime_error("aggregate target must be a reference");
        AggInfo ag;
        ag.valid = true;
        auto vit = sf.byName.find(e->base);
        if (solveMode && vit != sf.byName.end()) {
            const VarInfo& vi = vit->second;
            ag.isSolve = true;
            ag.solveBase = vi.base;
            if (e->accs.empty()) {
                ag.count = vi.count();
                return ag;
            }
            int flat = Flattener::staticFlat(vi, e->accs);
            if (flat < 0) throw std::runtime_error("solve aggregate requires a whole array or static indices in v0.1");
            ag.single = true;
            ag.count = 1;
            ag.solveSlot = flat;
            ag.singleAccess = asgnExpr(std::to_string(flat));
            return ag;
        }

        if (!structOfParam.count(e->base) || e->accs.empty() || !e->accs[0].isField) {
            throw std::runtime_error("aggregate target must be a solve variable or data array field");
        }
        const TypeExpr* ft = fieldType(e->base, e->accs[0].field);
        if (!ft || ft->kind == 0) throw std::runtime_error("aggregate target must be array-like");
        ag.dataPrefix = dataAccessPrefix(e->base);
        ag.dataField = e->accs[0].field;
        if (e->accs.size() == 1) {
            ag.count = ft->count();
            return ag;
        }
        if (e->accs.size() == 2 && !e->accs[1].isField) {
            string idx;
            if (ft->kind == 1) idx = ex(e->accs[1].idx[0].get());
            else idx = "(" + ex(e->accs[1].idx[0].get()) + ") * " + std::to_string(ft->c) + " + (" + ex(e->accs[1].idx[1].get()) + ")";
            ag.single = true;
            ag.count = 1;
            ag.singleAccess = "static_cast<int64_t>(" + ag.dataPrefix + ag.dataField + "[static_cast<size_t>(" + idx + ")])";
            return ag;
        }
        throw std::runtime_error("bad aggregate data reference");
    }

    string aggElem(const AggInfo& ag, const string& idx) const {
        if (ag.single) return ag.singleAccess;
        if (ag.isSolve) return asgnExpr(std::to_string(ag.solveBase) + " + static_cast<int>(" + idx + ")");
        return "static_cast<int64_t>(" + ag.dataPrefix + ag.dataField + "[static_cast<size_t>(" + idx + ")])";
    }

    string sumAgg(const AggInfo& ag) {
        string qi = fresh("dna_qi");
        string acc = fresh("dna_sum");
        std::ostringstream x;
        x << "([&]() -> int64_t { int64_t " << acc << " = 0; ";
        x << "for (int64_t " << qi << " = 0; " << qi << " < " << ag.count << "; ++" << qi << ") { ";
        x << acc << " += " << aggElem(ag, qi) << "; } return " << acc << "; })()";
        return x.str();
    }

    string alldiffAgg(const AggInfo& ag) {
        string qi = fresh("dna_i");
        string qj = fresh("dna_j");
        std::ostringstream x;
        x << "([&]() -> int64_t { for (int64_t " << qi << " = 0; " << qi << " < " << ag.count << "; ++" << qi << ") { ";
        x << "for (int64_t " << qj << " = " << qi << " + 1; " << qj << " < " << ag.count << "; ++" << qj << ") { ";
        x << "if (" << aggElem(ag, qi) << " == " << aggElem(ag, qj) << ") return 0; } } return 1; })()";
        return x.str();
    }

    string atmostAgg(const Expr* e, const AggInfo& ag) {
        string qi = fresh("dna_qi");
        string cnt = fresh("dna_count");
        std::ostringstream x;
        x << "([&]() -> int64_t { int64_t " << cnt << " = 0; ";
        x << "for (int64_t " << qi << " = 0; " << qi << " < " << ag.count << "; ++" << qi << ") { ";
        x << "if (" << aggElem(ag, qi) << " == (" << ex(e->c.get()) << ")) ++" << cnt << "; } ";
        x << "return (" << cnt << " <= (" << ex(e->a.get()) << ")) ? 1 : 0; })()";
        return x.str();
    }

    string ex(const Expr* e) {
        std::ostringstream x;
        switch (e->k) {
            case Expr::INTV:
                x << "static_cast<int64_t>(" << e->iv << ")";
                break;
            case Expr::BOOLV:
                x << (e->bv ? "static_cast<int64_t>(1)" : "static_cast<int64_t>(0)");
                break;
            case Expr::BIN:
                x << "(" << ex(e->a.get()) << " " << e->op << " " << ex(e->b.get()) << ")";
                break;
            case Expr::CMP:
                x << "((" << ex(e->a.get()) << " " << e->op << " " << ex(e->b.get()) << ") ? static_cast<int64_t>(1) : static_cast<int64_t>(0))";
                break;
            case Expr::IMPLIES:
                x << "(((" << ex(e->a.get()) << ") == 0 || (" << ex(e->b.get()) << ") != 0) ? static_cast<int64_t>(1) : static_cast<int64_t>(0))";
                break;
            case Expr::ALLDIFF:
                x << alldiffAgg(aggregate(e->a.get()));
                break;
            case Expr::ATMOST:
                x << atmostAgg(e, aggregate(e->b.get()));
                break;
            case Expr::SUM:
                x << sumAgg(aggregate(e->a.get()));
                break;
            case Expr::REF:
                x << refAcc(e);
                break;
        }
        return x.str();
    }
};

static bool hasTopLevelReturn(const vector<std::unique_ptr<Stmt>>& ss) {
    for (const auto& s : ss) if (s->k == Stmt::RETURN) return true;
    return false;
}

static void collectExactLocals(const vector<std::unique_ptr<Stmt>>& ss, std::set<string>& out) {
    for (const auto& s : ss) {
        if (s->k == Stmt::LET) out.insert(s->name);
        if (s->k == Stmt::FOR) {
            out.insert(s->iter);
            collectExactLocals(s->body, out);
        }
    }
}

static void emitCppExactBody(std::ostringstream& o, const vector<std::unique_ptr<Stmt>>& ss, CppEmitter& em, int ind) {
    string pad(static_cast<size_t>(ind) * 4, ' ');
    for (const auto& s : ss) {
        switch (s->k) {
            case Stmt::LET:
                o << pad << "const int64_t " << s->name << " = " << em.ex(s->value.get()) << ";\n";
                break;
            case Stmt::FOR:
                o << pad << "for (int64_t " << s->iter << " = " << s->lo << "; " << s->iter << " < " << s->hi << "; ++" << s->iter << ") {\n";
                emitCppExactBody(o, s->body, em, ind + 1);
                o << pad << "}\n";
                break;
            case Stmt::ASSERT:
                o << pad << "if ((" << em.ex(s->e1.get()) << ") == 0) { return static_cast<int64_t>(0); }\n";
                break;
            case Stmt::RETURN:
                o << pad << "return " << em.ex(s->e1.get()) << ";\n";
                break;
            default:
                break;
        }
    }
}

// ---------------------------------------------------------------------------
// C++ generation
// ---------------------------------------------------------------------------

static string generateCpp(const Program& pg, const SolveFlat& sf, const SolveDecl* solve) {
    std::ostringstream o;
    o << "// Auto-generated by dnac v0.1 -- DO NOT EDIT\n";
    o << "// Target: C++17, fixed layout, fixed static arena, pure C ABI.\n\n";
    o << "#include <cstddef>\n#include <cstdint>\n#include <cstring>\n\n";
    o << "#if defined(_WIN32)\n#define DNA_EXPORT __declspec(dllexport)\n#else\n#define DNA_EXPORT __attribute__((visibility(\"default\")))\n#endif\n";
    o << "#if defined(_MSC_VER)\n#define DNA_RESTRICT __restrict\n#elif defined(__GNUC__)\n#define DNA_RESTRICT __restrict__\n#else\n#define DNA_RESTRICT\n#endif\n\n";

    for (const auto& d : pg.datas) {
        o << "struct alignas(64) " << d.name << " {\n";
        for (const auto& f : d.fields) {
            const TypeExpr& t = f.second;
            o << "    " << cppScalar(t.st) << " " << f.first;
            if (t.kind == 1) o << "[" << t.n << "]";
            else if (t.kind == 2) o << "[" << (t.r * t.c) << "]";
            o << ";\n";
        }
        o << "};\n\n";
    }

    int asgnCount = std::max(1, sf.nvars);
    o << "struct DnaCtx {\n";
    if (solve) {
        for (const auto& p : solve->params) {
            if (p.isStruct) o << "    const " << p.structName << "* " << p.name << ";\n";
            else o << "    int64_t " << p.name << ";\n";
        }
    }
    if (!solve || solve->params.empty()) o << "    int32_t unused;\n";
    o << "};\n\n";
    o << "struct alignas(64) DnaArena {\n";
    o << "    DnaCtx ctx;\n";
    o << "    int64_t steps;\n";
    o << "    int32_t asgn[" << asgnCount << "];\n";
    o << "    uint8_t scratch[1024];\n";
    o << "};\n";
    o << "static_assert(sizeof(DnaArena) <= " << pg.memBytes << ", \"DnaArena exceeds declared @budget mem\");\n";
    o << "[[maybe_unused]] static thread_local DnaArena dna_arena = {};\n\n";

    // Exact helpers are internal i64 functions. Exported wrappers perform the ABI narrowing cast.
    for (const auto& x : pg.exacts) {
        CppEmitter em(pg, sf);
        em.exactMode = true;
        for (const auto& p : x.params) {
            if (p.isStruct) em.structOfParam[p.name] = p.structName;
            else em.scalarParams.insert(p.name);
        }
        collectExactLocals(x.body, em.localScalars);

        o << "[[maybe_unused]] static inline int64_t dnafn_" << x.name << "(";
        bool first = true;
        for (const auto& p : x.params) {
            if (!first) o << ", ";
            first = false;
            if (p.isStruct) o << "const " << p.structName << "* DNA_RESTRICT " << p.name;
            else o << "int64_t " << p.name;
        }
        o << ") {\n";
        emitCppExactBody(o, x.body, em, 1);
        if (!hasTopLevelReturn(x.body)) o << "    return static_cast<int64_t>(0);\n";
        o << "}\n\n";
    }

    if (solve) {
        o << "static const int32_t dna_lo[" << asgnCount << "] = {";
        for (int i = 0; i < asgnCount; ++i) {
            if (i) o << ",";
            o << (i < sf.nvars ? sf.lo[static_cast<size_t>(i)] : 0);
        }
        o << "};\n";
        o << "static const int32_t dna_hi[" << asgnCount << "] = {";
        for (int i = 0; i < asgnCount; ++i) {
            if (i) o << ",";
            o << (i < sf.nvars ? sf.hi[static_cast<size_t>(i)] : 0);
        }
        o << "};\n\n";

        CppEmitter em(pg, sf);
        em.solveMode = true;
        for (const auto& p : solve->params) {
            if (p.isStruct) em.structOfParam[p.name] = p.structName;
            else em.scalarParams.insert(p.name);
        }

        for (size_t i = 0; i < sf.constraints.size(); ++i) {
            o << "static inline int ck_" << i << "() { return static_cast<int>((" << em.ex(sf.constraints[i].root) << ") != 0); }\n";
        }
        o << "\nstatic inline bool dna_check_level(int k) {\n    switch (k) {\n";
        std::map<int, vector<int>> byLevel;
        vector<int> pre;
        for (size_t i = 0; i < sf.constraints.size(); ++i) {
            int md = sf.constraints[i].maxdep;
            if (md < 0) pre.push_back(static_cast<int>(i));
            else byLevel[md].push_back(static_cast<int>(i));
        }
        for (const auto& kv : byLevel) {
            o << "        case " << kv.first << ": ";
            for (int ci : kv.second) o << "if (!ck_" << ci << "()) return false; ";
            o << "break;\n";
        }
        o << "        default: break;\n    }\n    return true;\n}\n\n";

        o << "static inline bool dna_precheck() {\n";
        for (int ci : pre) o << "    if (!ck_" << ci << "()) return false;\n";
        o << "    return true;\n}\n\n";

        o << "static int dna_solve_rec(int k) {\n";
        o << "    if (k == " << sf.nvars << ") return 0;\n";
        o << "    for (int32_t v = dna_lo[k]; v <= dna_hi[k]; ++v) {\n";
        o << "        if (++dna_arena.steps > " << pg.steps << ") return 2;\n";
        o << "        dna_arena.asgn[k] = v;\n";
        o << "        if (!dna_check_level(k)) continue;\n";
        o << "        const int r = dna_solve_rec(k + 1);\n";
        o << "        if (r == 0) return 0;\n";
        o << "        if (r == 2) return 2;\n";
        o << "    }\n";
        o << "    return 1;\n}\n\n";
    }

    o << "extern \"C\" {\n";
    if (solve) {
        o << "DNA_EXPORT int32_t " << solve->name << "(";
        bool first = true;
        for (const auto& p : solve->params) {
            if (!first) o << ", ";
            first = false;
            if (p.isStruct) o << "const " << p.structName << "* DNA_RESTRICT " << p.name;
            else o << cppScalar(p.te.st) << " " << p.name;
        }
        o << ") {\n";
        for (const auto& p : solve->params) {
            if (p.isStruct) {
                o << "    if (" << p.name << " == nullptr) return 1;\n";
                o << "    dna_arena.ctx." << p.name << " = " << p.name << ";\n";
            } else {
                o << "    dna_arena.ctx." << p.name << " = static_cast<int64_t>(" << p.name << ");\n";
            }
        }
        o << "    dna_arena.steps = 0;\n";
        o << "    std::memset(dna_arena.asgn, 0, sizeof(dna_arena.asgn));\n";
        o << "    if (!dna_precheck()) return 1;\n";
        o << "    return dna_solve_rec(0);\n}\n\n";

        o << "DNA_EXPORT int32_t " << solve->name << "_solution(int32_t* out, int32_t cap) {\n";
        o << "    if (out == nullptr || cap < 0) return -1;\n";
        o << "    const int32_t n = " << sf.nvars << ";\n";
        o << "    for (int32_t i = 0; i < n && i < cap; ++i) out[i] = dna_arena.asgn[i];\n";
        o << "    return n;\n}\n";
    }

    for (const auto& x : pg.exacts) {
        if (x.name != pg.exportDecl.name) continue;
        o << "DNA_EXPORT " << cppScalar(x.ret) << " " << x.name << "(";
        bool first = true;
        for (const auto& p : x.params) {
            if (!first) o << ", ";
            first = false;
            if (p.isStruct) o << "const " << p.structName << "* DNA_RESTRICT " << p.name;
            else o << cppScalar(p.te.st) << " " << p.name;
        }
        o << ") {\n";
        for (const auto& p : x.params) {
            if (p.isStruct) o << "    if (" << p.name << " == nullptr) return static_cast<" << cppScalar(x.ret) << ">(0);\n";
        }
        o << "    return static_cast<" << cppScalar(x.ret) << ">(dnafn_" << x.name << "(";
        first = true;
        for (const auto& p : x.params) {
            if (!first) o << ", ";
            first = false;
            if (p.isStruct) o << p.name;
            else o << "static_cast<int64_t>(" << p.name << ")";
        }
        o << "));\n}\n";
    }
    o << "} // extern \"C\"\n";
    return o.str();
}

// ---------------------------------------------------------------------------
// Rust generation
// ---------------------------------------------------------------------------

struct RustEmitter {
    const Program& pg;
    const SolveFlat& sf;
    std::map<string, const DataDecl*> dataByName;
    std::map<string, string> structOfParam;
    std::set<string> scalarParams;
    std::set<string> localScalars;
    bool exactMode = false;
    bool solveMode = false;
    mutable int uid = 0;

    RustEmitter(const Program& p, const SolveFlat& s) : pg(p), sf(s) {
        for (const auto& d : pg.datas) dataByName[d.name] = &d;
    }

    string fresh(const string& stem) const { return stem + "_" + std::to_string(uid++); }

    string solveRef(const Expr* e, const VarInfo& vi) {
        int flat = Flattener::staticFlat(vi, e->accs);
        if (flat >= 0) return "(dna_asgn[" + std::to_string(flat) + "usize] as i64)";
        if (vi.te.kind == 1 && !e->accs.empty() && e->accs[0].idx.size() == 1) {
            return "(dna_asgn[(" + std::to_string(vi.base) + "i64 + (" + ex(e->accs[0].idx[0].get()) + ")) as usize] as i64)";
        }
        if (vi.te.kind == 2 && !e->accs.empty() && e->accs[0].idx.size() == 2) {
            return "(dna_asgn[(" + std::to_string(vi.base) + "i64 + ((" + ex(e->accs[0].idx[0].get()) + ") * " +
                   std::to_string(vi.te.c) + "i64 + (" + ex(e->accs[0].idx[1].get()) + "))) as usize] as i64)";
        }
        throw std::runtime_error("unsupported solve variable reference shape for Rust");
    }

    const TypeExpr* fieldType(const string& base, const string& field) const {
        auto sit = structOfParam.find(base);
        if (sit == structOfParam.end()) return nullptr;
        auto dit = dataByName.find(sit->second);
        if (dit == dataByName.end()) return nullptr;
        for (const auto& f : dit->second->fields) if (f.first == field) return &f.second;
        return nullptr;
    }

    string dataBaseExpr(const string& base) const {
        if (exactMode) return base;
        return "(*(dna_ctx." + base + " as *const " + structOfParam.at(base) + "))";
    }

    string dataRef(const Expr* e) {
        if (e->accs.empty() || !e->accs[0].isField) throw std::runtime_error("bad Rust data reference");
        const TypeExpr* ft = fieldType(e->base, e->accs[0].field);
        if (!ft) throw std::runtime_error("unknown Rust data field reference");
        string baseExpr = dataBaseExpr(e->base);
        string field = e->accs[0].field;
        if (ft->kind == 0) return "(" + baseExpr + "." + field + " as i64)";
        if (e->accs.size() != 2 || e->accs[1].isField) throw std::runtime_error("array data field requires index");
        string idx;
        if (ft->kind == 1) idx = ex(e->accs[1].idx[0].get());
        else idx = "((" + ex(e->accs[1].idx[0].get()) + ") * " + std::to_string(ft->c) + "i64 + (" + ex(e->accs[1].idx[1].get()) + "))";
        return "(" + baseExpr + "." + field + "[(" + idx + ") as usize] as i64)";
    }

    string refAcc(const Expr* e) {
        auto vit = sf.byName.find(e->base);
        if (solveMode && vit != sf.byName.end()) return solveRef(e, vit->second);
        if (e->accs.empty()) {
            if (exactMode && localScalars.count(e->base)) return "(" + e->base + " as i64)";
            if (scalarParams.count(e->base)) {
                if (exactMode) return "(" + e->base + " as i64)";
                return "(dna_ctx." + e->base + " as i64)";
            }
        }
        if (structOfParam.count(e->base)) return dataRef(e);
        throw std::runtime_error("unknown reference base during Rust emission: " + e->base);
    }

    AggInfo aggregate(const Expr* e) {
        AggInfo ag;
        ag.valid = true;
        auto vit = sf.byName.find(e->base);
        if (solveMode && vit != sf.byName.end()) {
            const VarInfo& vi = vit->second;
            ag.isSolve = true;
            ag.solveBase = vi.base;
            if (e->accs.empty()) {
                ag.count = vi.count();
                return ag;
            }
            int flat = Flattener::staticFlat(vi, e->accs);
            if (flat < 0) throw std::runtime_error("Rust solve aggregate requires whole array or static indices");
            ag.single = true;
            ag.count = 1;
            ag.singleAccess = "(dna_asgn[" + std::to_string(flat) + "usize] as i64)";
            return ag;
        }
        if (!structOfParam.count(e->base) || e->accs.empty() || !e->accs[0].isField) {
            throw std::runtime_error("Rust aggregate target must be solve variable or data array field");
        }
        const TypeExpr* ft = fieldType(e->base, e->accs[0].field);
        if (!ft || ft->kind == 0) throw std::runtime_error("Rust aggregate target must be array-like");
        ag.dataPrefix = dataBaseExpr(e->base);
        ag.dataField = e->accs[0].field;
        if (e->accs.size() == 1) {
            ag.count = ft->count();
            return ag;
        }
        if (e->accs.size() == 2 && !e->accs[1].isField) {
            string idx;
            if (ft->kind == 1) idx = ex(e->accs[1].idx[0].get());
            else idx = "((" + ex(e->accs[1].idx[0].get()) + ") * " + std::to_string(ft->c) + "i64 + (" + ex(e->accs[1].idx[1].get()) + "))";
            ag.single = true;
            ag.count = 1;
            ag.singleAccess = "(" + ag.dataPrefix + "." + ag.dataField + "[(" + idx + ") as usize] as i64)";
            return ag;
        }
        throw std::runtime_error("bad Rust aggregate data reference");
    }

    string aggElem(const AggInfo& ag, const string& idx) const {
        if (ag.single) return ag.singleAccess;
        if (ag.isSolve) return "(dna_asgn[(" + std::to_string(ag.solveBase) + "i64 + (" + idx + ")) as usize] as i64)";
        return "(" + ag.dataPrefix + "." + ag.dataField + "[(" + idx + ") as usize] as i64)";
    }

    string sumAgg(const AggInfo& ag) {
        string qi = fresh("dna_qi");
        string acc = fresh("dna_sum");
        std::ostringstream x;
        x << "({ let mut " << acc << ": i64 = 0; let mut " << qi << ": i64 = 0; ";
        x << "while " << qi << " < " << ag.count << "i64 { ";
        x << acc << " += " << aggElem(ag, qi) << "; " << qi << " += 1; } " << acc << " })";
        return x.str();
    }

    string alldiffAgg(const AggInfo& ag) {
        string qi = fresh("dna_i");
        string qj = fresh("dna_j");
        string out = fresh("dna_alldiff");
        std::ostringstream x;
        x << "({ let mut " << out << ": i64 = 1; let mut " << qi << ": i64 = 0; ";
        x << "while " << qi << " < " << ag.count << "i64 { let mut " << qj << ": i64 = " << qi << " + 1; ";
        x << "while " << qj << " < " << ag.count << "i64 { if " << aggElem(ag, qi) << " == " << aggElem(ag, qj)
          << " { " << out << " = 0; } " << qj << " += 1; } " << qi << " += 1; } " << out << " })";
        return x.str();
    }

    string atmostAgg(const Expr* e, const AggInfo& ag) {
        string qi = fresh("dna_qi");
        string cnt = fresh("dna_count");
        std::ostringstream x;
        x << "({ let mut " << cnt << ": i64 = 0; let mut " << qi << ": i64 = 0; ";
        x << "while " << qi << " < " << ag.count << "i64 { if " << aggElem(ag, qi) << " == (" << ex(e->c.get())
          << ") { " << cnt << " += 1; } " << qi << " += 1; } ";
        x << "if " << cnt << " <= (" << ex(e->a.get()) << ") { 1i64 } else { 0i64 } })";
        return x.str();
    }

    string ex(const Expr* e) {
        std::ostringstream x;
        switch (e->k) {
            case Expr::INTV:
                x << e->iv << "i64";
                break;
            case Expr::BOOLV:
                x << (e->bv ? "1i64" : "0i64");
                break;
            case Expr::BIN:
                x << "(" << ex(e->a.get()) << " " << e->op << " " << ex(e->b.get()) << ")";
                break;
            case Expr::CMP:
                x << "(if (" << ex(e->a.get()) << ") " << e->op << " (" << ex(e->b.get()) << ") { 1i64 } else { 0i64 })";
                break;
            case Expr::IMPLIES:
                x << "(if (" << ex(e->a.get()) << ") == 0 || (" << ex(e->b.get()) << ") != 0 { 1i64 } else { 0i64 })";
                break;
            case Expr::ALLDIFF:
                x << alldiffAgg(aggregate(e->a.get()));
                break;
            case Expr::ATMOST:
                x << atmostAgg(e, aggregate(e->b.get()));
                break;
            case Expr::SUM:
                x << sumAgg(aggregate(e->a.get()));
                break;
            case Expr::REF:
                x << refAcc(e);
                break;
        }
        return x.str();
    }
};

static void emitRustExactBody(std::ostringstream& o, const vector<std::unique_ptr<Stmt>>& ss, RustEmitter& em, int ind) {
    string pad(static_cast<size_t>(ind) * 4, ' ');
    for (const auto& s : ss) {
        switch (s->k) {
            case Stmt::LET:
                o << pad << "let " << s->name << ": i64 = " << em.ex(s->value.get()) << ";\n";
                break;
            case Stmt::FOR:
                o << pad << "for " << s->iter << " in " << s->lo << "i64.." << s->hi << "i64 {\n";
                emitRustExactBody(o, s->body, em, ind + 1);
                o << pad << "}\n";
                break;
            case Stmt::ASSERT:
                o << pad << "if (" << em.ex(s->e1.get()) << ") == 0 { return 0i64; }\n";
                break;
            case Stmt::RETURN:
                o << pad << "return " << em.ex(s->e1.get()) << ";\n";
                break;
            default:
                break;
        }
    }
}

static string generateRust(const Program& pg, const SolveFlat& sf, const SolveDecl* solve) {
    std::ostringstream o;
    o << "// Auto-generated by dnac v0.1 -- DO NOT EDIT\n";
    o << "// Target: Rust, repr(C) fixed layouts, extern C ABI, no heap allocation.\n";
    o << "// Parentheses are intentionally conservative because expressions are machine-generated.\n";
    o << "#![allow(unused_parens)]\n\n";

    for (const auto& d : pg.datas) {
        o << "#[repr(C, align(64))]\npub struct " << d.name << " {\n";
        for (const auto& f : d.fields) {
            const TypeExpr& t = f.second;
            o << "    pub " << f.first << ": ";
            if (t.kind == 1) o << "[" << rustScalar(t.st) << "; " << t.n << "]";
            else if (t.kind == 2) o << "[" << rustScalar(t.st) << "; " << (t.r * t.c) << "]";
            else o << rustScalar(t.st);
            o << ",\n";
        }
        o << "}\n\n";
    }

    for (const auto& x : pg.exacts) {
        RustEmitter em(pg, sf);
        em.exactMode = true;
        for (const auto& p : x.params) {
            if (p.isStruct) em.structOfParam[p.name] = p.structName;
            else em.scalarParams.insert(p.name);
        }
        collectExactLocals(x.body, em.localScalars);

        o << "#[allow(dead_code)]\nfn dnafn_" << x.name << "(";
        bool first = true;
        for (const auto& p : x.params) {
            if (!first) o << ", ";
            first = false;
            if (p.isStruct) o << p.name << ": &" << p.structName;
            else o << p.name << ": i64";
        }
        o << ") -> i64 {\n";
        emitRustExactBody(o, x.body, em, 1);
        if (!hasTopLevelReturn(x.body)) o << "    0i64\n";
        o << "}\n\n";
    }

    if (solve) {
        int n = std::max(1, sf.nvars);
        o << "#[allow(dead_code)]\n#[repr(C, align(64))]\nstruct DnaCtx {\n";
        for (const auto& p : solve->params) {
            if (p.isStruct) o << "    " << p.name << ": usize,\n";
            else o << "    " << p.name << ": i64,\n";
        }
        if (solve->params.empty()) o << "    unused: i32,\n";
        o << "}\n\n";
        o << "#[allow(dead_code)]\n#[repr(C, align(64))]\nstruct DnaArena {\n";
        o << "    ctx: DnaCtx,\n    steps: i64,\n    asgn: [i32; " << n << "],\n    scratch: [u8; 1024],\n}\n\n";
        o << "static mut DNA_ARENA: DnaArena = DnaArena {\n";
        o << "    ctx: DnaCtx { ";
        bool firstField = true;
        for (const auto& p : solve->params) {
            if (!firstField) o << ", ";
            firstField = false;
            o << p.name << (p.isStruct ? ": 0usize" : ": 0i64");
        }
        if (solve->params.empty()) o << "unused: 0i32";
        o << " },\n";
        o << "    steps: 0i64,\n    asgn: [0i32; " << n << "],\n    scratch: [0u8; 1024],\n};\n\n";

        o << "static DNA_LO: [i32; " << n << "] = [";
        for (int i = 0; i < n; ++i) {
            if (i) o << ",";
            o << (i < sf.nvars ? sf.lo[static_cast<size_t>(i)] : 0);
        }
        o << "];\n";
        o << "static DNA_HI: [i32; " << n << "] = [";
        for (int i = 0; i < n; ++i) {
            if (i) o << ",";
            o << (i < sf.nvars ? sf.hi[static_cast<size_t>(i)] : 0);
        }
        o << "];\n\n";

        RustEmitter em(pg, sf);
        em.solveMode = true;
        for (const auto& p : solve->params) {
            if (p.isStruct) em.structOfParam[p.name] = p.structName;
            else em.scalarParams.insert(p.name);
        }

        for (size_t i = 0; i < sf.constraints.size(); ++i) {
            o << "unsafe fn ck_" << i << "(dna_ctx: &DnaCtx, dna_asgn: &[i32; " << n << "]) -> i32 {\n";
            o << "    let _ = dna_ctx; let _ = dna_asgn;\n";
            o << "    if (" << em.ex(sf.constraints[i].root) << ") != 0 { 1 } else { 0 }\n}\n";
        }

        o << "\nunsafe fn dna_check_level(k: usize, dna_ctx: &DnaCtx, dna_asgn: &[i32; " << n << "]) -> bool {\n    match k {\n";
        std::map<int, vector<int>> byLevel;
        vector<int> pre;
        for (size_t i = 0; i < sf.constraints.size(); ++i) {
            int md = sf.constraints[i].maxdep;
            if (md < 0) pre.push_back(static_cast<int>(i));
            else byLevel[md].push_back(static_cast<int>(i));
        }
        for (const auto& kv : byLevel) {
            o << "        " << kv.first << " => {";
            for (int ci : kv.second) o << " if ck_" << ci << "(dna_ctx, dna_asgn) == 0 { return false; }";
            o << " true }\n";
        }
        o << "        _ => true,\n    }\n}\n\n";

        o << "unsafe fn dna_precheck(dna_ctx: &DnaCtx, dna_asgn: &[i32; " << n << "]) -> bool {\n";
        o << "    let _ = dna_ctx; let _ = dna_asgn;\n";
        for (int ci : pre) o << "    if ck_" << ci << "(dna_ctx, dna_asgn) == 0 { return false; }\n";
        o << "    true\n}\n\n";

        o << "unsafe fn dna_solve_rec(k: usize) -> i32 {\n";
        o << "    if k == " << sf.nvars << "usize { return 0; }\n";
        o << "    let mut v: i32 = DNA_LO[k];\n";
        o << "    while v <= DNA_HI[k] {\n";
        o << "        let arena = &mut *core::ptr::addr_of_mut!(DNA_ARENA);\n";
        o << "        arena.steps += 1;\n";
        o << "        if arena.steps > " << pg.steps << "i64 { return 2; }\n";
        o << "        arena.asgn[k] = v;\n";
        o << "        let ok = dna_check_level(k, &arena.ctx, &arena.asgn);\n";
        o << "        if ok {\n";
        o << "            let r = dna_solve_rec(k + 1usize);\n";
        o << "            if r == 0 { return 0; }\n";
        o << "            if r == 2 { return 2; }\n";
        o << "        }\n";
        o << "        v += 1;\n";
        o << "    }\n";
        o << "    1\n}\n\n";
    }

    if (solve) {
        o << "#[no_mangle]\npub extern \"C\" fn " << solve->name << "(";
        bool first = true;
        for (const auto& p : solve->params) {
            if (!first) o << ", ";
            first = false;
            if (p.isStruct) o << p.name << ": *const " << p.structName;
            else o << p.name << ": " << rustScalar(p.te.st);
        }
        o << ") -> i32 {\n";
        for (const auto& p : solve->params) if (p.isStruct) o << "    if " << p.name << ".is_null() { return 1; }\n";
        o << "    unsafe {\n        let arena = &mut *core::ptr::addr_of_mut!(DNA_ARENA);\n";
        for (const auto& p : solve->params) {
            if (p.isStruct) o << "        arena.ctx." << p.name << " = " << p.name << " as usize;\n";
            else o << "        arena.ctx." << p.name << " = " << p.name << " as i64;\n";
        }
        o << "        arena.steps = 0;\n";
        o << "        arena.asgn = [0i32; " << std::max(1, sf.nvars) << "];\n";
        o << "        if !dna_precheck(&arena.ctx, &arena.asgn) { return 1; }\n";
        o << "        dna_solve_rec(0usize)\n    }\n}\n\n";

        o << "#[no_mangle]\npub extern \"C\" fn " << solve->name << "_solution(out: *mut i32, cap: i32) -> i32 {\n";
        o << "    if out.is_null() || cap < 0 { return -1; }\n";
        o << "    unsafe {\n        let arena = &*core::ptr::addr_of!(DNA_ARENA);\n";
        o << "        let n: i32 = " << sf.nvars << ";\n";
        o << "        let mut i: i32 = 0;\n";
        o << "        while i < n && i < cap { *out.offset(i as isize) = arena.asgn[i as usize]; i += 1; }\n";
        o << "        n\n    }\n}\n\n";
    }

    for (const auto& x : pg.exacts) {
        if (x.name != pg.exportDecl.name) continue;
        o << "#[no_mangle]\npub extern \"C\" fn " << x.name << "(";
        bool first = true;
        for (const auto& p : x.params) {
            if (!first) o << ", ";
            first = false;
            if (p.isStruct) o << p.name << ": *const " << p.structName;
            else o << p.name << ": " << rustScalar(p.te.st);
        }
        o << ") -> " << rustScalar(x.ret) << " {\n";
        for (const auto& p : x.params) if (p.isStruct) o << "    if " << p.name << ".is_null() { return 0; }\n";
        bool needsUnsafe = std::any_of(x.params.begin(), x.params.end(), [](const Param& p) { return p.isStruct; });
        if (needsUnsafe) o << "    unsafe {\n        ";
        else o << "    ";
        o << "dnafn_" << x.name << "(";
        first = true;
        for (const auto& p : x.params) {
            if (!first) o << ", ";
            first = false;
            if (p.isStruct) o << "&*" << p.name;
            else o << p.name << " as i64";
        }
        o << ") as " << rustScalar(x.ret);
        if (needsUnsafe) o << "\n    }\n}";
        else o << "\n}";
        o << "\n";
    }
    return o.str();
}

// ---------------------------------------------------------------------------
// Driver and command implementation
// ---------------------------------------------------------------------------

static string readFile(const string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open input file: " + path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static void writeFile(const string& path, const string& content) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("cannot write file: " + path);
    out << content;
    if (!out) throw std::runtime_error("write failed: " + path);
}

struct Prepared {
    Program pg;
    SolveFlat sf;
    const SolveDecl* solve = nullptr;
    BudgetReport budget;
};

static Prepared prepare(const string& path) {
    Prepared out;
    const string src = readFile(path);
    scanConfusedSyntax(src);
    Lexer lx(src);
    Parser ps(lx.run());
    out.pg = ps.parse();
    Validator validator(out.pg);
    validator.validate();
    if (!out.pg.solves.empty()) {
        out.solve = &out.pg.solves[0];
        Flattener fl;
        Flattener::LoopEnv le;
        Flattener::LetEnv ee;
        fl.flattenStmts(out.solve->body, le, ee);
        fl.finalizeDeps();
        out.sf = std::move(fl.sf);
    }
    out.budget = estimateBudget(out.pg, out.sf);
    return out;
}

static void printReport(const Prepared& p) {
    std::cout << "[dnac] parse/type check ok: module " << p.pg.module << "\n";
    std::cout << "[dnac] language version: " << p.pg.versionMajor << "." << p.pg.versionMinor
              << (p.pg.versionDeclared ? " (declared)\n" : " (implicit default)\n");
    std::cout << "[dnac] static resource report:\n"
              << "  data layout bytes   : " << p.budget.dataBytes << "\n"
              << "  fixed arena bytes   : " << p.budget.arenaBytes << "\n"
              << "  var tables bytes    : " << p.budget.varTableBytes << " (" << p.budget.nvars << " slots)\n"
              << "  schedule tables est : " << p.budget.scheduleBytes << " (" << p.budget.nconstraints << " constraints)\n"
              << "  recursion stack est : " << p.budget.stackBytes << "\n"
              << "  fixed runtime est   : " << p.budget.fixedBytes << "\n"
              << "  total estimate      : " << p.budget.total << " bytes\n"
              << "  budget mem          : " << p.pg.memBytes << " bytes\n"
              << "  exact steps est     : " << p.budget.exactStepsMax << " (worst @exact invocation)\n"
              << "  budget steps        : " << p.pg.steps << " (@exact compile-time-enforced, @solve runtime-enforced)\n";
}

static bool overBudget(const Prepared& p) {
    return p.budget.total > p.pg.memBytes;
}

static bool overStepsBudget(const Prepared& p) {
    return p.budget.exactStepsMax > p.pg.steps;
}

static void printStepsRejection(const Prepared& p) {
    std::cerr << "[dnac] COMPILE-TIME BUDGET REJECTION: worst-case @exact step count " << p.budget.exactStepsMax
              << " exceeds declared steps budget " << p.pg.steps
              << " -- program refused before code generation or execution.\n";
}

static void printBudgetRejection(const Prepared& p) {
    std::cerr << "[dnac] COMPILE-TIME BUDGET REJECTION: estimate " << p.budget.total
              << " exceeds declared mem budget " << p.pg.memBytes
              << " -- program refused before code generation or execution.\n";
}

static bool asciiOnly(const string& s) {
    for (unsigned char ch : s) if (ch > 127) return false;
    return true;
}

static string joinPath(const string& a, const string& b) {
    if (a.empty()) return b;
    char last = a.back();
    if (last == '/' || last == '\\') return a + b;
    return a + "/" + b;
}

static string asciiBuildDir() {
    const char* candidates[] = {std::getenv("TEMP"), std::getenv("TMP"), "C:/Windows/Temp", "/tmp"};
    for (const char* c : candidates) {
        if (!c || !*c) continue;
        string root(c);
        if (!asciiOnly(root)) continue;
        return joinPath(root, "dnac_build_lane");
    }
    throw std::runtime_error("no ASCII-only temporary directory is available");
}

static void ensureDir(const string& path) {
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    if (ec) throw std::runtime_error("cannot create directory " + path + ": " + ec.message());
}

static bool copyBinary(const string& from, const string& to) {
    std::ifstream in(from, std::ios::binary);
    if (!in) return false;
    std::ofstream out(to, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << in.rdbuf();
    return static_cast<bool>(out);
}

static string shellQuote(const string& s) {
    if (s.find('"') != string::npos) throw std::runtime_error("paths containing double quotes are not supported");
    return "\"" + s + "\"";
}

static const char kSpecBrief[] = R"DNA(@module NAME;
@budget(mem = INT KB|MB, steps = INT);
@data Name { field: type; }
@exact name(params?) -> scalar { let/assert/return }
@solve name(params?) { var/domain/constraints }
@export c_abi name(params?) -> scalar;
bool
u8
i32
i64
u64
exact<W>
vec<T, N>
grid<T, R, C>
var x: type domain LO..HI;
domain LO..HI
alldiff(arrayref)
atmost(n, arrayref, value)
sum(arrayref)
implies(bool, bool)
for i in LO..HI { ... }
let x: scalar = expr;
assert expr;

@dna 0.1;
@module canonical;
@budget(mem = 1MB, steps = 4096);
@data Input {
  clues: grid<u8, 2, 2>;
}
@solve solveit(inp: Input) {
  var cell: grid<u8, 2, 2> domain 0..3;
  alldiff(cell);
  atmost(1, cell, 0);
  sum(cell) == 4;
  for r in 0..2 {
    implies(inp.clues[r, 0] == 0, cell[r, 0] == inp.clues[r, 0]);
  }
}
@export c_abi solveit(inp: Input) -> i32;
)DNA";

static int commandSpecBrief() {
    std::cout << kSpecBrief;
    return 0;
}

static int usage() {
    std::cerr << "usage:\n"
              << "  dnac spec --brief\n"
              << "  dnac check <file.dna>\n"
              << "  dnac translate <file.dna> --emit=cpp,rust --out-dir=<dir>\n"
              << "  dnac build <file.dna> --emit=cpp --out=<lib>\n";
    return 2;
}

static vector<string> splitComma(const string& s) {
    vector<string> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t comma = s.find(',', start);
        string item = comma == string::npos ? s.substr(start) : s.substr(start, comma - start);
        if (!item.empty()) out.push_back(item);
        if (comma == string::npos) break;
        start = comma + 1;
    }
    return out;
}

static int commandCheck(const string& input) {
    Prepared p = prepare(input);
    printReport(p);
    if (overBudget(p)) {
        printBudgetRejection(p);
        return 1;
    }
    if (overStepsBudget(p)) {
        printStepsRejection(p);
        return 1;
    }
    std::cout << "[dnac] budget check: PASS\n";
    return 0;
}

static int commandTranslate(const string& input, const vector<string>& emits, const string& outDir) {
    Prepared p = prepare(input);
    printReport(p);
    if (overBudget(p)) {
        printBudgetRejection(p);
        return 1;
    }
    if (overStepsBudget(p)) {
        printStepsRejection(p);
        return 1;
    }
    ensureDir(outDir);
    int rc = 0;
    for (const auto& emit : emits) {
        if (emit == "cpp") {
            string path = joinPath(outDir, p.pg.module + ".cpp");
            writeFile(path, generateCpp(p.pg, p.sf, p.solve));
            std::cout << "[dnac] emitted " << path << "\n";
        } else if (emit == "rust" || emit == "rs") {
            string path = joinPath(outDir, p.pg.module + ".rs");
            writeFile(path, generateRust(p.pg, p.sf, p.solve));
            std::cout << "[dnac] emitted " << path << "\n";
        } else {
            std::cerr << "[dnac] unknown emit target: " << emit << "\n";
            rc = 2;
        }
    }
    return rc;
}

static int commandBuild(const string& input, const string& emit, const string& outPath) {
    if (emit != "cpp") {
        std::cerr << "[dnac] build currently supports only --emit=cpp\n";
        return 2;
    }
    Prepared p = prepare(input);
    printReport(p);
    if (overBudget(p)) {
        printBudgetRejection(p);
        return 1;
    }
    if (overStepsBudget(p)) {
        printStepsRejection(p);
        return 1;
    }

    string bdir = asciiBuildDir();
    ensureDir(bdir);
    string cppPath = joinPath(bdir, p.pg.module + ".cpp");
    writeFile(cppPath, generateCpp(p.pg, p.sf, p.solve));
    if (!asciiOnly(cppPath)) throw std::runtime_error("internal error: non-ASCII build lane");

    bool exeMode = outPath.size() >= 4 && outPath.substr(outPath.size() - 4) == ".exe";
#ifdef _WIN32
    const string sharedExt = ".dll";
#else
    const string sharedExt = ".so";
#endif
    string artifact = joinPath(bdir, p.pg.module + (exeMode ? ".exe" : sharedExt));
    std::ostringstream cmd;
    cmd << "g++ -std=c++17 -O3 -Wall -Wextra -Werror ";
    if (!exeMode) cmd << "-shared -static -static-libgcc -static-libstdc++ ";
    cmd << "-o " << shellQuote(artifact) << " " << shellQuote(cppPath);
    std::cout << "[dnac] build: " << cmd.str() << "\n";
    int rc = std::system(cmd.str().c_str());
    if (rc != 0) {
        std::cerr << "[dnac] g++ failed with exit code " << rc << "\n";
        return 1;
    }

    string parent = std::filesystem::path(outPath).parent_path().string();
    if (!parent.empty()) ensureDir(parent);
    if (!copyBinary(artifact, outPath)) {
        std::cerr << "[dnac] failed to copy artifact back to " << outPath << "\n";
        return 1;
    }
    std::cout << "[dnac] built " << outPath << "\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 2 && string(argv[1]) == "spec") {
        if (argc == 3 && string(argv[2]) == "--brief") return commandSpecBrief();
        return usage();
    }
    if (argc < 3) return usage();
    string cmd = argv[1];
    string input = argv[2];
    try {
        if (cmd == "check") {
            return commandCheck(input);
        }
        if (cmd == "translate") {
            string emitArg;
            string outDir = ".";
            for (int i = 3; i < argc; ++i) {
                string a = argv[i];
                if (a.rfind("--emit=", 0) == 0) emitArg = a.substr(7);
                else if (a.rfind("--out-dir=", 0) == 0) outDir = a.substr(10);
                else {
                    std::cerr << "unknown translate argument: " << a << "\n";
                    return usage();
                }
            }
            if (emitArg.empty()) {
                std::cerr << "translate requires --emit=cpp,rust\n";
                return usage();
            }
            return commandTranslate(input, splitComma(emitArg), outDir);
        }
        if (cmd == "build") {
            string emit = "cpp";
            string out;
            for (int i = 3; i < argc; ++i) {
                string a = argv[i];
                if (a.rfind("--emit=", 0) == 0) emit = a.substr(7);
                else if (a.rfind("--out=", 0) == 0) out = a.substr(6);
                else {
                    std::cerr << "unknown build argument: " << a << "\n";
                    return usage();
                }
            }
            if (out.empty()) {
                std::cerr << "build requires --out=<lib>\n";
                return usage();
            }
            return commandBuild(input, emit, out);
        }
        return usage();
    } catch (const std::exception& e) {
        const string what = e.what();
        if (what.rfind("error[E", 0) == 0) std::cerr << what << "\n";
        else std::cerr << "dnac error: " << what << "\n";
        return 1;
    }
}
