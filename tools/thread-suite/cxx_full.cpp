// cxx-full: libc++ with localization, wide characters and filesystem as a shared
// library (LIBCXX_FULL=1 tools/build-libcxx.sh), what ICU, Skia and Ladybird use:
// streams, locale, regex, filesystem, format, wide strings, chrono, exceptions
// crossing shared libraries. Run by tools/run-thread-suite.sh; exits 0 only if
// everything passed.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <locale>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

static int total, failed;
static void check(bool ok, const char* what) {
    total++;
    if (!ok) {
        failed++;
        std::printf("  FAIL: %s\n", what);
    }
    std::fflush(stdout);
}

// Defined in another shared library (cxx_full_lib.cpp): an exception thrown there.
void throw_from_library(int kind);
int run_callback(const std::function<int(int)>& f, int x);

struct Local : std::runtime_error {
    using std::runtime_error::runtime_error;
};

int main() {
    // streams and locale
    std::ostringstream out;
    out << "x=" << 42 << ' ' << 1.5 << ' ' << std::hex << 255;
    check(out.str() == "x=42 1.5 ff", "ostringstream and manipulators");
    std::istringstream in("17 2.5 word");
    int i = 0;
    double d = 0;
    std::string word;
    in >> i >> d >> word;
    check(i == 17 && d == 2.5 && word == "word", "istringstream");
    check(std::locale::classic().name() == "C", "the classic locale");
    bool made = true;
    try {
        std::locale utf("");
        (void)utf;
    } catch (const std::exception&) {
        made = false;
    }
    check(made, "the user's locale can be made");
    check(std::isalpha('q', std::locale::classic()) && std::toupper('q', std::locale::classic()) == 'Q', "ctype facets");

    // files through streams and filesystem
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / "cxx-full";
    std::error_code ec;
    fs::remove_all(dir, ec);
    check(fs::create_directories(dir / "a" / "b"), "create_directories");
    {
        std::ofstream f(dir / "a" / "text.txt");
        f << "line one\nline two\n";
    }
    check(fs::file_size(dir / "a" / "text.txt") == 18, "ofstream and file_size");
    std::ifstream f(dir / "a" / "text.txt");
    std::string line;
    int lines = 0;
    while (std::getline(f, line)) lines++;
    check(lines == 2, "ifstream and getline");
    std::set<std::string> names;
    for (const auto& e : fs::recursive_directory_iterator(dir)) names.insert(e.path().filename().string());
    check(names == std::set<std::string>{"a", "b", "text.txt"}, "recursive_directory_iterator");
    fs::rename(dir / "a" / "text.txt", dir / "moved.txt");
    check(fs::exists(dir / "moved.txt") && !fs::exists(dir / "a" / "text.txt"), "rename");
    check(fs::copy_file(dir / "moved.txt", dir / "copy.txt"), "copy_file");
    check(fs::remove_all(dir) > 0 && !fs::exists(dir), "remove_all");
    try {
        fs::file_size("/no/such/file");
        check(false, "a filesystem error throws");
    } catch (const fs::filesystem_error& e) {
        check(e.code().value() == ENOENT, "a filesystem error throws with ENOENT");
    }

    // format, regex, strings, wide strings
    check(std::format("{:>5}|{:.2f}|{:#x}|{}", "ab", 3.14159, 255, true) == "   ab|3.14|0xff|true", "std::format");
    std::smatch m;
    std::string text = "name=value; other=42";
    check(std::regex_search(text, m, std::regex(R"((\w+)=(\d+))")) && m[1] == "other" && m[2] == "42", "std::regex");
    std::wstring wide = L"grüße";
    check(wide.size() == 5 && std::to_wstring(42) == L"42", "wide strings");
    std::wostringstream wout;
    wout << L"w" << 7;
    check(wout.str() == L"w7", "wide streams");
    check(std::stod("2.5e3") == 2500.0 && std::to_string(7) == "7", "conversions");

    // threads, futures, random, chrono
    auto future = std::async(std::launch::async, [] { return 6 * 7; });
    check(future.get() == 42, "std::async");
    std::random_device rd;
    std::mt19937 gen(rd());
    check(std::uniform_int_distribution<int>(1, 6)(gen) >= 1, "random_device and mt19937");
    auto t0 = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    check(std::chrono::steady_clock::now() - t0 >= std::chrono::milliseconds(20), "steady_clock and sleep_for");
    std::shared_ptr<int> shared = std::make_shared<int>(5);
    std::vector<std::thread> threads;
    std::mutex mutex;
    int sum = 0;
    for (int k = 0; k < 4; k++) threads.emplace_back([&, shared] {
        std::lock_guard<std::mutex> lock(mutex);
        sum += *shared;
    });
    for (auto& t : threads) t.join();
    check(sum == 20, "shared_ptr and mutex across threads");

    // exceptions and callbacks across shared libraries
    try {
        throw_from_library(1);
        check(false, "a runtime_error crosses a library");
    } catch (const std::runtime_error& e) {
        check(std::string(e.what()) == "from the library", "a runtime_error crosses a library");
    }
    try {
        throw_from_library(2);
        check(false, "a std::exception subclass crosses a library");
    } catch (const std::out_of_range&) {
        check(true, "a std::exception subclass crosses a library");
    }
    try {
        throw Local("here");
    } catch (const std::exception& e) {
        check(std::string(e.what()) == "here", "an exception of this program's own type");
    }
    check(run_callback([](int x) { return x * 3; }, 14) == 42, "std::function crosses a library");
    try {
        run_callback([](int) -> int { throw std::logic_error("callback"); }, 1);
        check(false, "an exception through a library's frame");
    } catch (const std::logic_error& e) {
        check(std::string(e.what()) == "callback", "an exception through a library's frame");
    }
    std::cout << "cxx-full: " << (total - failed) << " of " << total << " passed" << std::endl;
    return failed ? 1 : 0;
}
