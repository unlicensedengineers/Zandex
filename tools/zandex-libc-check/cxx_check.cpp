#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <atomic>
#include <locale>
#include <unistd.h>

static int fails = 0, passes = 0;

// Its destructor must run at exit (crtbegin.o's __cxa_finalize): it prints after the score.
struct AtExit { ~AtExit() { std::printf("[zcxx] static destructor ran\n"); } };
static AtExit at_exit;
#define CHECK(c, what) do { if (c) passes++; else { fails++; std::printf("FAIL %s\n", what); } } while (0)

int main() {
    std::cout << "[zcxx] hello from clang for x86_64-unknown-zandex\n";
    try { throw std::runtime_error("boom"); }
    catch (const std::exception& e) { CHECK(std::string(e.what()) == "boom", "exception"); }
    std::map<std::string, int> m{{"a", 1}, {"b", 2}};
    CHECK(m["b"] == 2, "map");
    std::ostringstream os; os << 42 << " " << 1.5; CHECK(os.str() == "42 1.5", "ostringstream");
    std::wstring w = L"wide"; CHECK(w.size() == 4, "wstring");
    std::atomic<int> n{0}; std::mutex mu; std::vector<std::thread> ts;
    for (int i = 0; i < 4; i++) ts.emplace_back([&] { for (int k = 0; k < 1000; k++) { n++; std::lock_guard g(mu); } });
    for (auto& t : ts) t.join();
    CHECK(n == 4000, "threads");
    std::atomic<int> flag{0};
    std::thread waker([&] { usleep(20000); flag = 1; flag.notify_one(); });
    flag.wait(0); waker.join(); CHECK(flag == 1, "atomic wait");
    namespace fs = std::filesystem;
    fs::path d = "zcxx-dir";
    fs::create_directories(d / "sub");
    { std::ofstream f(d / "sub" / "x.txt"); f << "line\n"; }
    std::ifstream in(d / "sub" / "x.txt"); std::string l; std::getline(in, l);
    CHECK(l == "line", "fstream");
    int count = 0; for (auto& e : fs::recursive_directory_iterator(d)) { (void)e; count++; }
    CHECK(count == 2, "directory iterator");
    CHECK(fs::file_size(d / "sub" / "x.txt") == 5, "file_size");
    fs::remove_all(d); CHECK(!fs::exists(d), "remove_all");
    CHECK(fs::current_path().is_absolute(), "current_path");
    std::locale loc(""); (void)loc; passes++;
    std::printf("[zcxx] SCORE pass=%d fail=%d\n", passes, fails);
    return fails != 0;
}
