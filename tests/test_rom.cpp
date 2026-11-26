// Unit tests for ROM import and the FDS disk format. No ROM data needed: everything here is synthetic.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "nes/fds.hpp"
#include "rom/importer.hpp"
#include "rom/sha1.hpp"

static int g_failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            ++g_failures;                                                 \
        }                                                                 \
    } while (0)

static std::string hash_of(const std::string& s) {
    return smbg::to_hex(smbg::sha1(reinterpret_cast<const uint8_t*>(s.data()), s.size()));
}

static void test_sha1_vectors() {
    CHECK(hash_of("") == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    CHECK(hash_of("abc") == "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK(hash_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    std::string million(1000000, 'a');
    CHECK(hash_of(million) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
    // Lengths around the 56/64-byte padding boundary
    CHECK(hash_of(std::string(55, 'x')).size() == 40);
    CHECK(hash_of(std::string(56, 'x')) != hash_of(std::string(57, 'x')));
}

static void test_ines_header_stripped() {
    std::vector<uint8_t> f = {'N', 'E', 'S', 0x1a, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 100; ++i) f.push_back(uint8_t(i));
    auto imgs = smbg::decode_file("game.nes", f);
    CHECK(imgs.size() == 1);
    CHECK(imgs[0].data.size() == 100);
    CHECK(imgs[0].data[0] == 0 && imgs[0].data[99] == 99);
    CHECK(imgs[0].kind_guess == smbg::RomKind::NES);
}

static void test_ines_trainer_stripped() {
    std::vector<uint8_t> f = {'N', 'E', 'S', 0x1a, 1, 1, 0x04, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    f.resize(16 + 512, 0xEE);
    f.push_back(0x42);
    auto imgs = smbg::decode_file("t.nes", f);
    CHECK(imgs.size() == 1 && imgs[0].data.size() == 1 && imgs[0].data[0] == 0x42);
}

static void test_fds_headers() {
    std::vector<uint8_t> raw = {0x01};
    const char* sig = "*NINTENDO-HVC*";
    raw.insert(raw.end(), sig, sig + 14);
    raw.resize(64, 0);

    auto a = smbg::decode_file("disk.fds", raw);
    CHECK(a.size() == 1 && a[0].data == raw && a[0].kind_guess == smbg::RomKind::FDS);

    std::vector<uint8_t> headered = {'F', 'D', 'S', 0x1a, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    headered.insert(headered.end(), raw.begin(), raw.end());
    auto b = smbg::decode_file("disk.fds", headered);
    CHECK(b.size() == 1 && b[0].data == raw);
}

static void test_snes_copier_header() {
    std::vector<uint8_t> f(512 + 1024, 0);
    f[512] = 0x78;
    auto imgs = smbg::decode_file("x.smc", f);
    CHECK(imgs.size() == 1 && imgs[0].data.size() == 1024 && imgs[0].data[0] == 0x78);

    std::vector<uint8_t> clean(2048, 1);
    auto imgs2 = smbg::decode_file("x.sfc", clean);
    CHECK(imgs2.size() == 1 && imgs2[0].data.size() == 2048);
}

static void test_bad_zip_reports_error() {
    std::vector<uint8_t> junk(100, 0x55);
    std::string err;
    auto imgs = smbg::decode_file("broken.zip", junk, &err);
    CHECK(imgs.empty());
    CHECK(!err.empty());
}

static void test_db_lookup() {
    CHECK(smbg::known_roms().size() == size_t(smbg::kGameCount));
    for (const auto& k : smbg::known_roms()) {
        CHECK(std::strlen(k.sha1) == 40);
        CHECK(smbg::find_known_by_sha1(k.sha1) == &k);
        CHECK(smbg::find_known_by_id(k.id) == &k);
    }
    CHECK(smbg::find_known_by_sha1("0000000000000000000000000000000000000000") == nullptr);
    CHECK(smbg::find_ignored_by_sha1("832abcfce0e4a6f8e215fd8a71803836a179862d") != nullptr);
}

// FDS save path: .fds side -> raw gapped disk (what the drive emulation reads and
// writes) -> back to .fds must be lossless.
static void test_fds_raw_roundtrip() {
    std::vector<uint8_t> side(65500, 0);
    size_t p = 0;
    side[p] = 1;  // disk info block (56 bytes)
    std::memcpy(&side[p + 1], "*NINTENDO-HVC*", 14);
    p += 56;
    side[p] = 2;  // file count
    side[p + 1] = 1;
    p += 2;
    side[p] = 3;  // file header: size 5 at offset 13
    side[p + 13] = 5;
    side[p + 14] = 0;
    p += 16;
    side[p] = 4;  // file data
    for (int i = 0; i < 5; ++i) side[p + 1 + size_t(i)] = uint8_t(0xA0 + i);

    const auto raw = smbg::nes::fds_side_to_raw(side.data(), side.size());
    CHECK(raw.size() >= 65500);
    std::vector<uint8_t> back;
    CHECK(smbg::nes::fds_raw_to_side(raw, back));
    CHECK(back == side);
}

int main() {
    test_fds_raw_roundtrip();
    test_sha1_vectors();
    test_ines_header_stripped();
    test_ines_trainer_stripped();
    test_fds_headers();
    test_snes_copier_header();
    test_bad_zip_reports_error();
    test_db_lookup();
    if (g_failures == 0) std::puts("all ROM tests passed");
    return g_failures == 0 ? 0 : 1;
}
