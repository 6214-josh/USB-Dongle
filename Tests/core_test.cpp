#include "Core.h"
#include <iostream>
#include <thread>
#include <atomic>
#include <stdexcept>
#include <chrono>
using namespace usb;
using namespace std::chrono_literals;
void test(bool b, const char* s)
{
    if (!b)
        throw std::runtime_error(s);
    std::cout << "PASS " << s << std::endl;
}

template <class F> bool wait(F f)
{
    for (int i = 0; i < 150; ++i)
    {
        if (f())
            return true;
        std::this_thread::sleep_for(50ms);
    }
    return false;
}

int main(int argc, char** argv)
{
    try
    {
        if (argc == 2 && std::string(argv[1]) == "--vector")
        {
            std::string l;
            std::getline(std::cin, l);
            auto m = parse(l);
            std::cout << sign(m, "CHANGE_ME_TO_A_LONG_RANDOM_SECRET_KEY") << "\n"
                      << verify("測試Password!", m) << "\n";
            return 0;
        }
        auto dir =
            std::filesystem::temp_directory_path() /
            ("usb-core-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir);
        auto key = "test-only-long-key-123456";
        auto pw = password("測試Password!");
        test(verify("測試Password!", pw) && !verify("wrong", pw), "PBKDF2 good/bad password");
        test(parse(json(pw)) == pw && get(parse("{\"a\":\"\\u4e2d\\ud83d\\ude00\"}"), "a") == "中😀",
             "JSON Unicode and roundtrip");
        auto push = makePush("PC1", "new", key);
        test(validPush(push, "PC1", key) && !validPush(push, "PC2", key) &&
                 !validPush(push, "PC1", "wrong-key"),
             "HMAC target and key checks");
        push["hash"] = pw["hash"];
        test(!validPush(push, "PC1", key), "reject tampered HMAC");
        std::atomic<int> events{0}, updates{0}, rejects{0};
        Server s(key,
                 [&](Msg m)
                 {
                     if (get(m, "type") == "USB_ARRIVAL" && get(m, "volume_name") == "測試")
                         ++events;
                     if (get(m, "type") == "USB_REMOVAL")
                         ++events;
                 });
        unsigned short port = 49321;
        s.start("127.0.0.1", port);
        {
            Client c(dir, "PC1", "127.0.0.1", key,
                     [&](Msg m)
                     {
                         if (get(m, "type") == "PASSWORD_UPDATED")
                             ++updates;
                         if (get(m, "type") == "PASSWORD_REJECTED")
                             ++rejects;
                     });
            test(c.check("Admin@1234"), "initial password");
            c.enqueue({{"type", "USB_ARRIVAL"}, {"drive", "E:"}, {"volume_name", "測試"}});
            c.start("127.0.0.1", port);
            test(wait([&] { return events == 1 && c.pending() == 0 && s.clients().size() == 1; }),
                 "TCP HELLO/WELCOME and offline queue delivery");
            c.enqueue({{"type", "USB_REMOVAL"}, {"drive", "E:"}});
            test(wait([&] { return events == 2; }), "live event delivery");
            test(s.push("PC1", "new password") == 1, "targeted password send");
            test(wait([&] { return updates == 1; }) && c.check("new password") && !c.check("Admin@1234"),
                 "client applies password");
            s.stop();
            c.stop();
            c.enqueue({{"type", "USB_ARRIVAL"}, {"volume_name", "測試"}});
            test(c.pending() == 1, "offline persistence");
        }
        s.start("127.0.0.1", port);
        {
            Client c(dir, "PC1", "127.0.0.1", key, [](Msg) {});
            test(c.check("new password") && c.pending() == 1, "restart reload password and queue");
            c.start("127.0.0.1", port);
            test(wait([&] { return events == 3 && c.pending() == 0; }), "reconnect drains queue");
            test(s.push("*", "all password") == 1 && wait([&] { return c.check("all password"); }),
                 "broadcast password");
            c.stop();
        }
        s.stop();
        std::filesystem::remove_all(dir);
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << "FAIL " << e.what() << std::endl;
        return 1;
    }
}
