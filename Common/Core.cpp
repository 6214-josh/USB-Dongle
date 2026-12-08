#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#else
#include <sys/socket.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <cerrno>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#endif
#include "Core.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <utility>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <cctype>
#include <cstring>
namespace usb
{
using namespace std::chrono_literals;
using Bytes = std::vector<unsigned char>;
std::string get(const Msg& m, const std::string& k)
{
    auto i = m.find(k);
    return i == m.end() ? "" : i->second;
}

static void require(bool b, const char* s)
{
    if (!b)
        throw std::runtime_error(s);
}

static void utf8(std::string& s, unsigned n)
{
    require(n <= 0x10ffff && !(n >= 0xd800 && n <= 0xdfff), "invalid unicode");
    if (n < 128)
        s += char(n);
    else if (n < 2048)
    {
        s += char(0xc0 | (n >> 6));
        s += char(0x80 | (n & 63));
    }
    else if (n < 65536)
    {
        s += char(0xe0 | (n >> 12));
        s += char(0x80 | ((n >> 6) & 63));
        s += char(0x80 | (n & 63));
    }
    else
    {
        s += char(0xf0 | (n >> 18));
        s += char(0x80 | ((n >> 12) & 63));
        s += char(0x80 | ((n >> 6) & 63));
        s += char(0x80 | (n & 63));
    }
}

static std::string quote(const std::string& s)
{
    std::string out = "\"";
    const char* h = "0123456789abcdef";
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\')
        {
            out += '\\';
            out += char(c);
        }
        else if (c < 32)
        {
            out += "\\u00";
            out += h[c >> 4];
            out += h[c & 15];
        }
        else
            out += char(c);
    }
    return out + '"';
}

std::string json(const Msg& m)
{
    std::string s = "{";
    for (auto& [k, v] : m)
    {
        if (s.size() > 1)
            s += ',';
        s += quote(k) + ":";
        if (k == "iterations" && !v.empty() &&
            std::all_of(v.begin(), v.end(), [](unsigned char c) { return std::isdigit(c); }))
            s += v;
        else
            s += quote(v);
    }
    return s + "}";
}
struct Parser
{
    const std::string& s;
    size_t i = 0;
    void ws()
    {
        while (i < s.size() && std::isspace((unsigned char)s[i]))
            ++i;
    }

    bool take(char c)
    {
        ws();
        if (i < s.size() && s[i] == c)
        {
            ++i;
            return true;
        }
        return false;
    }

    unsigned hex()
    {
        unsigned n = 0;
        for (int j = 0; j < 4; ++j)
        {
            require(i < s.size(), "short unicode");
            char c = s[i++];
            int v = c >= '0' && c <= '9'   ? c - '0'
                    : c >= 'a' && c <= 'f' ? c - 'a' + 10
                    : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                           : -1;
            require(v >= 0, "invalid hex");
            n = n * 16 + v;
        }
        return n;
    }

    std::string str()
    {
        require(take('"'), "expected string");
        std::string r;
        while (i < s.size())
        {
            unsigned char c = s[i++];
            if (c == '"')
                return r;
            require(c >= 32, "invalid control");
            if (c != '\\')
            {
                r += char(c);
                continue;
            }
            require(i < s.size(), "short escape");
            switch (c = s[i++])
            {
            case '"':
            case '\\':
            case '/':
                r += char(c);
                break;
            case 'b':
                r += '\b';
                break;
            case 'f':
                r += '\f';
                break;
            case 'n':
                r += '\n';
                break;
            case 'r':
                r += '\r';
                break;
            case 't':
                r += '\t';
                break;
            case 'u':
            {
                auto n = hex();
                if (n >= 0xd800 && n <= 0xdbff)
                {
                    require(i + 2 <= s.size() && s[i] == '\\' && s[i + 1] == 'u', "missing surrogate");
                    i += 2;
                    auto l = hex();
                    require(l >= 0xdc00 && l <= 0xdfff, "invalid surrogate");
                    n = 0x10000 + ((n - 0xd800) << 10) + (l - 0xdc00);
                }
                utf8(r, n);
                break;
            }
            default:
                throw std::runtime_error("bad escape");
            }
        }
        throw std::runtime_error("unterminated string");
    }

    std::string val()
    {
        ws();
        if (i < s.size() && s[i] == '"')
            return str();
        auto b = i;
        while (i < s.size() && std::isdigit((unsigned char)s[i]))
            ++i;
        require(i > b, "expected scalar");
        return s.substr(b, i - b);
    }
};
Msg parse(const std::string& s)
{
    Parser p{s};
    Msg m;
    require(p.take('{'), "expected object");
    if (!p.take('}'))
    {
        do
        {
            auto k = p.str();
            require(p.take(':'), "expected colon");
            require(m.emplace(k, p.val()).second, "duplicate key");
        } while (p.take(','));
        require(p.take('}'), "expected closing brace");
    }
    p.ws();
    require(p.i == s.size(), "trailing JSON");
    return m;
}

std::string now()
{
    auto t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char b[32];
    std::strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%S", &tm);
    return b;
}
static const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static std::string b64(const Bytes& b)
{
    std::string r;
    for (size_t i = 0; i < b.size(); i += 3)
    {
        unsigned n = unsigned(b[i]) << 16;
        if (i + 1 < b.size())
            n |= unsigned(b[i + 1]) << 8;
        if (i + 2 < b.size())
            n |= b[i + 2];
        r += alphabet[(n >> 18) & 63];
        r += alphabet[(n >> 12) & 63];
        r += i + 1 < b.size() ? alphabet[(n >> 6) & 63] : '=';
        r += i + 2 < b.size() ? alphabet[n & 63] : '=';
    }
    return r;
}

static Bytes un64(const std::string& s)
{
    require(s.size() % 4 == 0 && s.size() <= 256, "invalid base64");
    Bytes b;
    for (size_t i = 0; i < s.size(); i += 4)
    {
        unsigned n = 0;
        for (size_t j = 0; j < 4; ++j)
        {
            auto c = s[i + j];
            auto k = alphabet.find(c);
            if (c == '=')
            {
                require(i + 4 == s.size() && j >= 2, "bad padding");
                k = 0;
            }
            else
                require(k != std::string::npos, "bad base64");
            n = (n << 6) | unsigned(k);
        }
        b.push_back(n >> 16);
        if (s[i + 2] != '=')
            b.push_back(n >> 8);
        if (s[i + 3] != '=')
            b.push_back(n);
    }
    require(b64(b) == s, "noncanonical base64");
    return b;
}

static bool equal(const std::string& a, const std::string& b)
{
    if (a.size() != b.size())
        return false;
    unsigned d = 0;
    for (size_t i = 0; i < a.size(); ++i)
        d |= (unsigned char)a[i] ^ (unsigned char)b[i];
    return d == 0;
}
#ifdef _WIN32
struct Alg
{
    BCRYPT_ALG_HANDLE h = nullptr;
    Alg()
    {
        require(BCryptOpenAlgorithmProvider(&h, BCRYPT_SHA256_ALGORITHM, nullptr,
                                            BCRYPT_ALG_HANDLE_HMAC_FLAG) >= 0,
                "CNG open");
    }

    ~Alg()
    {
        BCryptCloseAlgorithmProvider(h, 0);
    }
};

static Bytes digest(const std::string& key, const std::string& s)
{
    Alg a;
    Bytes out(32);
    require(BCryptHash(a.h, (PUCHAR)key.data(), (ULONG)key.size(), (PUCHAR)s.data(), (ULONG)s.size(),
                       out.data(), 32) >= 0,
            "CNG HMAC");
    return out;
}

static Bytes derive(const std::string& pw, const Bytes& salt, int it)
{
    Alg a;
    Bytes out(32);
    require(BCryptDeriveKeyPBKDF2(a.h, (PUCHAR)pw.data(), (ULONG)pw.size(), (PUCHAR)salt.data(),
                                  (ULONG)salt.size(), it, out.data(), 32, 0) >= 0,
            "CNG PBKDF2");
    return out;
}

static Bytes randomSalt()
{
    Bytes b(16);
    require(BCryptGenRandom(nullptr, b.data(), 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG) >= 0, "CNG RNG");
    return b;
}
#else
static Bytes digest(const std::string& key, const std::string& s)
{
    Bytes b(32);
    unsigned n = 0;
    require(HMAC(EVP_sha256(), key.data(), int(key.size()), (const unsigned char*)s.data(), s.size(),
                 b.data(), &n) != nullptr &&
                n == 32,
            "HMAC");
    return b;
}

static Bytes derive(const std::string& pw, const Bytes& salt, int it)
{
    Bytes b(32);
    require(PKCS5_PBKDF2_HMAC(pw.data(), int(pw.size()), salt.data(), int(salt.size()), it, EVP_sha256(), 32,
                              b.data()) == 1,
            "PBKDF2");
    return b;
}

static Bytes randomSalt()
{
    Bytes b(16);
    require(RAND_bytes(b.data(), 16) == 1, "RNG");
    return b;
}
#endif
std::string sign(const Msg& m, const std::string& key)
{
    std::string s;
    for (auto k : {"type", "ts", "computer", "salt", "hash", "iterations"})
    {
        if (std::string(k) != "type")
            s += '|';
        s += get(m, k);
    }
    return b64(digest(key, s));
}

Msg password(const std::string& pw)
{
    require(!pw.empty() && pw.size() <= 1024, "invalid password length");
    auto salt = randomSalt();
    return {{"salt", b64(salt)}, {"hash", b64(derive(pw, salt, 200000))}, {"iterations", "200000"}};
}

bool validPassword(const Msg& m)
{
    try
    {
        auto it = get(m, "iterations");
        return it == "200000" && un64(get(m, "salt")).size() == 16 && un64(get(m, "hash")).size() == 32;
    }
    catch (...)
    {
        return false;
    }
}

bool verify(const std::string& pw, const Msg& m)
{
    try
    {
        return validPassword(m) && pw.size() <= 1024 &&
               equal(b64(derive(pw, un64(get(m, "salt")), 200000)), get(m, "hash"));
    }
    catch (...)
    {
        return false;
    }
}

bool validPush(const Msg& m, const std::string& name, const std::string& key)
{
    return get(m, "type") == "ADMIN_SET_PASSWORD" &&
           (get(m, "computer") == name || get(m, "computer") == "*") && validPassword(m) &&
           equal(sign(m, key), get(m, "hmac"));
}

Msg makePush(const std::string& target, const std::string& pw, const std::string& key)
{
    auto m = password(pw);
    m["type"] = "ADMIN_SET_PASSWORD";
    m["computer"] = target;
    m["ts"] = now();
    m["hmac"] = sign(m, key);
    return m;
}

std::string readFile(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    require(bool(f), "read file failed");
    return {std::istreambuf_iterator<char>(f), {}};
}

void writeFile(const std::filesystem::path& p, const std::string& s)
{
    auto tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(s.data(), s.size());
        f.flush();
        require(bool(f), "write file failed");
    }
#ifdef _WIN32
    require(MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0,
            "replace file failed");
#else
    std::filesystem::rename(tmp, p);
#endif
}
#ifdef _WIN32
using Sock = SOCKET;
constexpr Sock bad = INVALID_SOCKET;
static void init()
{
    static struct W
    {
        W()
        {
            WSADATA d{};
            require(WSAStartup(MAKEWORD(2, 2), &d) == 0, "WSAStartup");
        }
        ~W()
        {
            WSACleanup();
        }
    } w;
}

static void closeSock(Sock s)
{
    closesocket(s);
}

static int err()
{
    return WSAGetLastError();
}

static bool again()
{
    auto e = err();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
}

static void nonblock(Sock s)
{
    u_long v = 1;
    require(ioctlsocket(s, FIONBIO, &v) == 0, "nonblock");
}
#else
using Sock = int;
constexpr Sock bad = -1;
static void init()
{
}

static void closeSock(Sock s)
{
    close(s);
}

static bool again()
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS;
}

static void nonblock(Sock s)
{
    require(fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK) == 0, "nonblock");
}
#endif
struct Socket
{
    Sock s;
    explicit Socket(Sock v = bad) : s(v)
    {
    }

    ~Socket()
    {
        if (s != bad)
            closeSock(s);
    }
    Socket(const Socket&) = delete;
};

static bool ready(Sock s, bool wr, int ms)
{
    fd_set f;
    FD_ZERO(&f);
    FD_SET(s, &f);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    return select(
#ifdef _WIN32
               0,
#else
               s + 1,
#endif
               wr ? nullptr : &f, wr ? &f : nullptr, nullptr, &tv) > 0;
}

static void sendLine(Sock s, const Msg& m)
{
    auto data = json(m) + "\n";
    size_t pos = 0;
    auto deadline = std::chrono::steady_clock::now() + 3s;
    while (pos < data.size())
    {
        require(std::chrono::steady_clock::now() < deadline, "send timeout");
        if (!ready(s, true, 100))
            continue;
        int n = send(s, data.data() + pos, int(data.size() - pos),
#ifdef _WIN32
                     0
#else
                     MSG_NOSIGNAL
#endif
        );
        if (n < 0 && again())
            continue;
        require(n > 0, "send failed");
        pos += n;
    }
}

static std::vector<Msg> receive(Sock s, std::string& buf)
{
    if (!ready(s, false, 100))
        return {};
    char b[4096];
    int n = recv(s, b, sizeof b, 0);
    if (n < 0 && again())
        return {};
    require(n > 0, "disconnected");
    buf.append(b, n);
    require(buf.size() <= 65536, "message too large");
    std::vector<Msg> out;
    size_t i;
    while ((i = buf.find('\n')) != std::string::npos)
    {
        auto line = buf.substr(0, i);
        buf.erase(0, i + 1);
        if (!line.empty())
            out.push_back(parse(line));
    }
    return out;
}

static std::unique_ptr<Socket> connectTo(const std::string& host, unsigned short port)
{
    init();
    addrinfo h{}, *res = nullptr;
    h.ai_family = AF_INET;
    h.ai_socktype = SOCK_STREAM;
    require(getaddrinfo(host.c_str(), std::to_string(port).c_str(), &h, &res) == 0, "DNS failed");
    std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> owner(res, freeaddrinfo);
    for (auto a = res; a; a = a->ai_next)
    {
        auto s = std::make_unique<Socket>(socket(a->ai_family, a->ai_socktype, a->ai_protocol));
        if (s->s == bad)
            continue;
        nonblock(s->s);
        if (connect(s->s, a->ai_addr, int(a->ai_addrlen)) == 0)
            return s;
        if (!again() || !ready(s->s, true, 2000))
            continue;
        int e = 0;
#ifdef _WIN32
        int len = sizeof e;
#else
        socklen_t len = sizeof e;
#endif
        if (getsockopt(s->s, SOL_SOCKET, SO_ERROR, (char*)&e, &len) == 0 && e == 0)
            return s;
    }
    throw std::runtime_error("connect failed");
}

std::string hostname()
{
    init();
    char b[256]{};
    return gethostname(b, sizeof b - 1) == 0 ? b : "UNKNOWN";
}

std::string localIps()
{
    init();
    addrinfo h{}, *res = nullptr;
    h.ai_family = AF_INET;
    std::string r;
    if (getaddrinfo(hostname().c_str(), nullptr, &h, &res) == 0)
    {
        for (auto a = res; a; a = a->ai_next)
        {
            char b[INET_ADDRSTRLEN]{};
            if (inet_ntop(AF_INET, &((sockaddr_in*)a->ai_addr)->sin_addr, b, sizeof b) &&
                std::string(b).rfind("127.", 0) != 0 && r.find(b) == std::string::npos)
            {
                if (!r.empty())
                    r += ", ";
                r += b;
            }
        }
        freeaddrinfo(res);
    }
    return r.empty() ? "127.0.0.1" : r;
}
struct Server::Impl
{
    std::string key;
    Callback cb;
    std::atomic<bool> running{false};
    std::thread listener;
    std::mutex mu;
    struct Peer
    {
        std::unique_ptr<Socket> sock;
        std::mutex send;
        std::string name, ip, addr;
        std::atomic<bool> done{false};
        std::thread worker;
    };
    std::vector<std::shared_ptr<Peer>> peers;
    Impl(std::string k, Callback c) : key(std::move(k)), cb(std::move(c))
    {
    }

    void emit(Msg m)
    {
        try
        {
            cb(std::move(m));
        }
        catch (...)
        {
        }
    }

    void work(std::shared_ptr<Peer> p)
    {
        std::string buf;
        try
        {
            auto deadline = std::chrono::steady_clock::now() + 5s;
            while (running && !p->done)
            {
                auto msgs = receive(p->sock->s, buf);
                for (auto& m : msgs)
                {
                    auto type = get(m, "type");
                    if (type == "HELLO")
                    {
                        auto name = get(m, "computer");
                        require(!name.empty() && name.size() <= 255, "bad computer");
                        {
                            std::lock_guard<std::mutex> l(mu);
                            require(p->name.empty(), "duplicate hello");
                            for (auto& q : peers)
                                if (q != p && q->name == name)
                                    q->done = true;
                            p->name = name;
                            p->ip = get(m, "client_ip");
                        }
                        {
                            std::lock_guard<std::mutex> l(p->send);
                            sendLine(p->sock->s, {{"type", "WELCOME"}, {"ts", now()}});
                        }
                        emit({{"type", "CLIENTS_CHANGED"}});
                    }
                    else if ((type == "USB_ARRIVAL" || type == "USB_REMOVAL") && !p->name.empty() &&
                             get(m, "computer") == p->name)
                    {
                        m["peer"] = p->addr;
                        emit(m);
                    }
                }
                if (p->name.empty() && std::chrono::steady_clock::now() > deadline)
                    break;
            }
        }
        catch (...)
        {
        }
        p->done = true;
        emit({{"type", "CLIENTS_CHANGED"}});
    }

    void reap()
    {
        std::vector<std::shared_ptr<Peer>> dead;
        {
            std::lock_guard<std::mutex> l(mu);
            auto i = peers.begin();
            while (i != peers.end())
            {
                if ((*i)->done)
                {
                    dead.push_back(*i);
                    i = peers.erase(i);
                }
                else
                    ++i;
            }
        }
        for (auto& p : dead)
            if (p->worker.joinable())
                p->worker.join();
    }
};

Server::Server(std::string key, Callback cb) : p(new Impl(std::move(key), std::move(cb)))
{
    require(p->key.size() >= 16, "shared key too short");
}
Server::~Server()
{
    stop();
}

void Server::start(const std::string& bind, unsigned short port)
{
    stop();
    init();
    auto s = std::make_shared<Socket>(socket(AF_INET, SOCK_STREAM, 0));
    require(s->s != bad, "socket failed");
    int one = 1;
#ifdef _WIN32
    setsockopt(s->s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char*)&one, sizeof one);
#else
    setsockopt(s->s, SOL_SOCKET, SO_REUSEADDR, (char*)&one, sizeof one);
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    require(inet_pton(AF_INET, bind.c_str(), &a.sin_addr) == 1, "invalid bind address");
    require(::bind(s->s, (sockaddr*)&a, sizeof a) == 0 && listen(s->s, 32) == 0, "bind/listen failed");
    nonblock(s->s);
    p->running = true;
    p->listener = std::thread(
        [this, s]
        {
            while (p->running)
            {
                p->reap();
                if (!ready(s->s, false, 100))
                    continue;
                sockaddr_in a{};
#ifdef _WIN32
                int n = sizeof a;
#else
                socklen_t n = sizeof a;
#endif
                Sock raw = accept(s->s, (sockaddr*)&a, &n);
                if (raw == bad)
                    continue;
                auto q = std::make_shared<Impl::Peer>();
                q->sock = std::make_unique<Socket>(raw);
                try
                {
                    nonblock(raw);
                }
                catch (...)
                {
                    continue;
                }
                char ip[INET_ADDRSTRLEN]{};
                inet_ntop(AF_INET, &a.sin_addr, ip, sizeof ip);
                q->addr = std::string(ip) + ":" + std::to_string(ntohs(a.sin_port));
                {
                    std::lock_guard<std::mutex> l(p->mu);
                    if (p->peers.size() >= 100)
                        continue;
                    p->peers.push_back(q);
                }
                q->worker = std::thread([this, q] { p->work(q); });
            }
        });
}

void Server::stop()
{
    p->running = false;
    if (p->listener.joinable())
        p->listener.join();
    std::vector<std::shared_ptr<Impl::Peer>> peers;
    {
        std::lock_guard<std::mutex> l(p->mu);
        peers.swap(p->peers);
    }
    for (auto& q : peers)
        if (q->worker.joinable())
            q->worker.join();
}

std::vector<Msg> Server::clients()
{
    std::lock_guard<std::mutex> l(p->mu);
    std::vector<Msg> r;
    for (auto& q : p->peers)
        if (!q->done && !q->name.empty())
            r.push_back({{"computer", q->name}, {"client_ip", q->ip}});
    return r;
}

int Server::push(const std::string& target, const std::string& pw)
{
    auto m = makePush(target, pw, p->key);
    std::vector<std::shared_ptr<Impl::Peer>> v;
    {
        std::lock_guard<std::mutex> l(p->mu);
        for (auto& q : p->peers)
            if (!q->done && !q->name.empty() && (target == "*" || q->name == target))
                v.push_back(q);
    }
    int n = 0;
    for (auto& q : v)
        try
        {
            std::lock_guard<std::mutex> l(q->send);
            sendLine(q->sock->s, m);
            ++n;
        }
        catch (...)
        {
            q->done = true;
        }
    return n;
}
struct Client::Impl
{
    std::filesystem::path dir;
    std::string name, ip, key;
    Callback cb;
    std::mutex mu;
    Msg pw;
    std::vector<Msg> queue;
    std::atomic<bool> running{false};
    std::thread worker;
    Impl(std::filesystem::path d, std::string n, std::string i, std::string k, Callback c)
        : dir(std::move(d)), name(std::move(n)), ip(std::move(i)), key(std::move(k)), cb(std::move(c))
    {
        require(key.size() >= 16, "shared key too short");
        std::filesystem::create_directories(dir);
        auto file = dir / "unlock_password.json";
        if (std::filesystem::exists(file))
        {
            pw = parse(readFile(file));
            require(validPassword(pw), "password store invalid");
        }
        else
        {
            pw = password("Admin@1234");
            writeFile(file, json(pw));
        }
        file = dir / "pending_events.jsonl";
        if (std::filesystem::exists(file))
        {
            std::istringstream in(readFile(file));
            std::string line;
            while (std::getline(in, line))
                if (!line.empty())
                    queue.push_back(parse(line));
        }
    }

    void emit(Msg m)
    {
        try
        {
            cb(std::move(m));
        }
        catch (...)
        {
        }
    }

    void saveQueue()
    {
        std::string s;
        for (auto& m : queue)
            s += json(m) + "\n";
        writeFile(dir / "pending_events.jsonl", s);
    }

    void handle(const Msg& m)
    {
        if (get(m, "type") != "ADMIN_SET_PASSWORD")
            return;
        try
        {
            if (!validPush(m, name, key))
            {
                emit({{"type", "PASSWORD_REJECTED"}});
                return;
            }
            Msg next{
                {"salt", get(m, "salt")}, {"hash", get(m, "hash")}, {"iterations", get(m, "iterations")}};
            {
                std::lock_guard<std::mutex> l(mu);
                writeFile(dir / "unlock_password.json", json(next));
                pw = next;
            }
            emit({{"type", "PASSWORD_UPDATED"}});
        }
        catch (...)
        {
            emit({{"type", "PASSWORD_REJECTED"}});
        }
    }

    void loop(std::string host, unsigned short port)
    {
        while (running)
        {
            try
            {
                auto s = connectTo(host, port);
                sendLine(s->s, {{"type", "HELLO"}, {"ts", now()}, {"computer", name}, {"client_ip", ip}});
                std::string buf;
                bool welcome = false;
                auto deadline = std::chrono::steady_clock::now() + 5s;
                while (running && !welcome && std::chrono::steady_clock::now() < deadline)
                {
                    for (auto& m : receive(s->s, buf))
                    {
                        if (get(m, "type") == "WELCOME")
                        {
                            welcome = true;
                            emit({{"type", "CONNECTED"}});
                        }
                        else if (welcome)
                            handle(m);
                    }
                }
                require(welcome, "WELCOME timeout");
                while (running)
                {
                    Msg front;
                    {
                        std::lock_guard<std::mutex> l(mu);
                        if (!queue.empty())
                            front = queue.front();
                    }
                    if (!front.empty())
                    {
                        sendLine(s->s, front);
                        std::lock_guard<std::mutex> l(mu);
                        auto old = queue.front();
                        queue.erase(queue.begin());
                        try
                        {
                            saveQueue();
                        }
                        catch (...)
                        {
                            queue.insert(queue.begin(), old);
                            throw;
                        }
                    }
                    for (auto& m : receive(s->s, buf))
                        handle(m);
                }
            }
            catch (const std::exception& e)
            {
                if (running)
                    emit({{"type", "DISCONNECTED"}, {"error", e.what()}});
            }
            for (int i = 0; i < 20 && running; ++i)
                std::this_thread::sleep_for(100ms);
        }
        emit({{"type", "DISCONNECTED"}});
    }
};

Client::Client(std::filesystem::path dir, std::string name, std::string ip, std::string key, Callback cb)
    : p(new Impl(std::move(dir), std::move(name), std::move(ip), std::move(key), std::move(cb)))
{
}
Client::~Client()
{
    stop();
}

void Client::start(std::string host, unsigned short port)
{
    stop();
    p->running = true;
    p->worker = std::thread([this, host = std::move(host), port] { p->loop(host, port); });
}

void Client::stop()
{
    p->running = false;
    if (p->worker.joinable())
        p->worker.join();
}

void Client::enqueue(Msg m)
{
    m["computer"] = p->name;
    m["client_ip"] = p->ip;
    if (get(m, "ts").empty())
        m["ts"] = now();
    std::lock_guard<std::mutex> l(p->mu);
    p->queue.push_back(std::move(m));
    try
    {
        p->saveQueue();
    }
    catch (...)
    {
        p->queue.pop_back();
        throw;
    }
}

bool Client::check(const std::string& pw)
{
    Msg m;
    {
        std::lock_guard<std::mutex> l(p->mu);
        m = p->pw;
    }
    return verify(pw, m);
}

size_t Client::pending()
{
    std::lock_guard<std::mutex> l(p->mu);
    return p->queue.size();
}
}
