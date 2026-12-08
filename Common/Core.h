#pragma once
#include <string>
#include <map>
#include <vector>
#include <functional>
#include <memory>
#include <filesystem>
namespace usb
{
using Msg = std::map<std::string, std::string>;
std::string get(const Msg&, const std::string&);
std::string json(const Msg&);
Msg parse(const std::string&);
std::string now();
std::string sign(const Msg&, const std::string& key);
Msg password(const std::string& pw);
bool verify(const std::string&, const Msg&);
bool validPassword(const Msg&);
bool validPush(const Msg&, const std::string& name, const std::string& key);
Msg makePush(const std::string& target, const std::string& pw, const std::string& key);
void writeFile(const std::filesystem::path&, const std::string&);
std::string readFile(const std::filesystem::path&);
std::string hostname();
std::string localIps();
class Server
{
    struct Impl;
    std::unique_ptr<Impl> p;

public:
    using Callback = std::function<void(Msg)>;
    Server(std::string key, Callback cb);
    ~Server();
    void start(const std::string& bind = "0.0.0.0", unsigned short port = 48999);
    void stop();
    std::vector<Msg> clients();
    int push(const std::string& target, const std::string& pw);
};

class Client
{
    struct Impl;
    std::unique_ptr<Impl> p;

public:
    using Callback = std::function<void(Msg)>;
    Client(std::filesystem::path dir, std::string name, std::string ip, std::string key, Callback cb);
    ~Client();
    void start(std::string host, unsigned short port = 48999);
    void stop();
    void enqueue(Msg event);
    bool check(const std::string& pw);
    size_t pending();
};
}
