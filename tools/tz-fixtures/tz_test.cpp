// mlibc's time zone logic (options/ansi/include/mlibc/tz.hpp) against glibc's:
// every zone file given, random moments and local times, POSIX strings, and
// damaged files (under ASan/UBSan).
#include <mlibc/tz.hpp>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

using namespace mlibc::tz;

static long gChecks, gFails;

static void fail(const std::string &what) {
	if (++gFails <= 25)
		printf("FAIL %s\n", what.c_str());
}

static std::string show(const struct tm &t) {
	char b[96];
	snprintf(b, sizeof(b), "%d-%d-%d %d:%d:%d w%d y%d dst%d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour,
	         t.tm_min, t.tm_sec, t.tm_wday, t.tm_yday, t.tm_isdst);
	return b;
}

static void compare(const Zone &zone, const std::string &name, std::mt19937_64 &rng, int rounds) {
	setenv("TZ", name.c_str(), 1);
	tzset();
	// 1902 to 2100, and closely around changes: hours either side of one.
	// (glibc applies a POSIX string's rules only from 1970 on; `mktime` below goes back up to 2 years.)
	std::uniform_int_distribution<int64_t> when(zone.isFile ? -2145916800 : 63072000, 4102444800);
	std::uniform_int_distribution<int64_t> near(-8000, 8000);
	std::vector<int64_t> moments;
	for (int i = 0; i < rounds; i++)
		moments.push_back(when(rng));
	for (int y = zone.isFile ? 1970 : 1973; y < 2045; y += 3) {
		int64_t from = daysFromCivil(y, 1, 1) * 86400;
		for (int d = 0; d < 366; d++) {
			if (zone.lookup(from + d * 86400).offset != zone.lookup(from + (d + 1) * 86400).offset)
				for (int k = 0; k < 6; k++)
					moments.push_back(from + d * 86400 + 43200 + near(rng) * 5);
		}
	}
	for (int64_t t : moments) {
		const time_t tt = t;
		struct tm want = {}, got = {};
		localtime_r(&tt, &want);
		const Info info = zone.lookup(t);
		breakDown(t + info.offset, &got);
		got.tm_isdst = info.dst;
		gChecks++;
		if (show(want) != show(got) || want.tm_gmtoff != info.offset || strcmp(want.tm_zone, info.name))
			fail(name + " @" + std::to_string(t) + " glibc " + show(want) + " " + want.tm_zone + ", ours " + show(got) + " " + info.name);
		// Back again, with the daylight flag telling a doubled hour apart.
		struct tm back = got;
		gChecks++;
		const int64_t ours = zone.toUtc(buildUp(back), back.tm_isdst);
		// (Two hours of the same kind, where a zone's standard time changed: either.)
		const Info read = zone.lookup(ours);
		if (ours != t && (ours + read.offset != t + info.offset || read.dst != info.dst))
			fail(name + " back @" + std::to_string(t) + " ours " + std::to_string(ours));
		// Without the flag, fields out of range: glibc's answer, or in a
		// doubled or skipped hour one as good (the same time read back, or an hour on).
		struct tm loose = got;
		loose.tm_isdst = -1;
		loose.tm_mday += static_cast<int>(near(rng) / 50);
		loose.tm_mon += static_cast<int>(near(rng) / 800);
		loose.tm_min += static_cast<int>(near(rng));
		const int64_t local = buildUp(loose);
		const int64_t mine = zone.toUtc(local, -1);
		struct tm copy = loose;
		const int64_t glibc = mktime(&copy);
		gChecks++;
		if (mine != glibc) {
			const bool twice = mine + zone.lookup(mine).offset == local && glibc + zone.lookup(glibc).offset == local;
			const bool skipped = mine + zone.lookup(mine).offset != local && glibc + zone.lookup(glibc).offset != local;
			if (!twice && !skipped)
				fail(name + " mktime " + show(loose) + " glibc " + std::to_string(glibc) + ", ours " + std::to_string(mine));
		}
	}
}

int main(int argc, char **argv) {
	std::mt19937_64 rng(20261228);
	// The calendar: every kind of year, before 1970 too, fields and the way back.
	std::uniform_int_distribution<int64_t> wide(-100000000000, 300000000000);
	for (int i = 0; i < 300000; i++) {
		const time_t t = wide(rng);
		struct tm want = {}, got = {};
		gmtime_r(&t, &want);
		breakDown(t, &got);
		gChecks++;
		if (show(want) != show(got) || buildUp(got) != t)
			fail("calendar @" + std::to_string(t) + " glibc " + show(want) + ", ours " + show(got));
	}
	// ("EST5EDT" alone is not here: glibc takes the zone file of that name.)
	for (const char *s : {"UTC0", "CET-1CEST,M3.5.0,M10.5.0/3", "EST5EDT,M3.2.0,M11.1.0", "<+0330>-3:30",
	                      "NZST-12NZDT,M9.5.0,M4.1.0/3", "AEST-10AEDT,M10.1.0,M4.1.0/3", "XXX3YYY,J60/0,J300/1",
	                      "AAA-2BBB-4,59/1,299", "IST-1GMT0,M10.5.0,M3.5.0/1", "<-02>2<-01>,M3.5.0/-1,M10.5.0/0"}) {
		Zone zone = {};
		if (!parsePosix(s, &zone.posix)) {
			fail(std::string("not parsed: ") + s);
			continue;
		}
		compare(zone, s, rng, 400);
	}
	for (const char *s : {"", "Europe/Amsterdam", "UTC", "AB3", "<UTC0", "UTC25", "UTC+-3", "ABCDEFGHIJKLMNOPQRST3", "CET-1:99"}) {
		Posix p;
		gChecks++;
		if (parsePosix(s, &p))
			fail(std::string("parsed: ") + s);
	}
	int files = 0;
	for (int i = 1; i < argc; i++) {
		std::ifstream in(argv[i], std::ios::binary);
		const std::vector<char> read((std::istreambuf_iterator<char>(in)), {});
		std::vector<uint8_t> bytes(read.begin(), read.end());
		if (bytes.size() < 4 || memcmp(bytes.data(), "TZif", 4))
			continue;
		Zone zone = {};
		zone.isFile = true;
		if (!zone.file.parse(bytes.data(), bytes.size())) {
			fail(std::string("not parsed: ") + argv[i]);
			continue;
		}
		files++;
		compare(zone, argv[i], rng, 60);
		// Damage: refused or read, never out of bounds.
		for (int k = 0; k < 150; k++) {
			std::vector<uint8_t> bad(bytes.begin(), bytes.end() - (k % 3 ? 0 : rng() % bytes.size()));
			bad.shrink_to_fit();
			for (int n = 0; n < k % 5 && !bad.empty(); n++)
				bad[k % 2 ? rng() % bad.size() : rng() % std::min<size_t>(bad.size(), 90)] = static_cast<uint8_t>(rng());
			File f = {};
			gChecks++;
			if (f.parse(bad.data(), bad.size()))
				for (int64_t t : {int64_t{-3000000000}, int64_t{0}, int64_t{1800000000}, int64_t{5000000000}})
					gChecks += strlen(f.lookup(t).name) < 4096;
		}
	}
	printf("[tz] %d zone files, SCORE pass=%ld fail=%ld\n", files, gChecks - gFails, gFails);
	return gFails != 0;
}
