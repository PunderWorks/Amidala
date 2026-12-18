// test_sound_upload.cpp
// Unit tests for sound_upload.h: a sound uploaded from the web UI goes onto
// the SD card through a temp file, with the library's naming rules, a
// replace that needs asking for, and nothing left behind when it fails.
// FakeFs is a map of path -> contents (paths compare case-insensitively,
// like FAT).

#include <map>
#include <string>
#include <vector>
#include <strings.h>
#include "audio/sound_upload.h"
#include <unity.h>

struct CaseLess {
    bool operator()(const std::string &a, const std::string &b) const { return strcasecmp(a.c_str(), b.c_str()) < 0; }
};

struct FakeFs : SoundFs {
    std::map<std::string, std::string, CaseLess> files;
    std::map<std::string, bool, CaseLess> dirs;
    std::string open;          // the path being written, or ""
    size_t room = 1 << 20;     // bytes before the card is full
    bool failOpen = false, failRename = false, failMkdir = false;
    std::vector<std::string> removed;

    bool exists(const char *p) override { return files.count(p) || dirs.count(p); }
    bool mkdir(const char *p) override {
        if (failMkdir) return false;
        dirs[p] = true;
        return true;
    }
    bool rmdir(const char *p) override { return dirs.erase(p) > 0; }
    bool openWrite(const char *p) override {
        if (failOpen) return false;
        open = p;
        files[p] = "";
        return true;
    }
    size_t write(const uint8_t *d, size_t n) override {
        size_t k = n < room ? n : room;
        room -= k;
        files[open].append((const char *)d, k);
        return k;
    }
    void close() override { open.clear(); }
    bool remove(const char *p) override {
        removed.push_back(p);
        return files.erase(p) > 0;
    }
    bool rename(const char *from, const char *to) override {
        if (failRename || !files.count(from)) return false;
        files[to] = files[from];
        files.erase(from);
        return true;
    }
};

static SoundLibrary *gLib = nullptr;  // ~90 KB: too big for the stack

void setUp() {
    if (!gLib) gLib = new SoundLibrary();
    gLib->clear();
    gLib->add("", "beep.mp3", 100);
    gLib->add("happy", "chirp.wav", 100);
    gLib->finish();
}
void tearDown() {}

static const uint8_t kData[] = {1, 2, 3, 4, 5};

static void sendAll(SoundUpload &u) {
    u.write(kData, 3);
    u.write(kData + 3, 2);
}

void test_a_new_sound_lands_in_its_folder_through_a_temp_file() {
    FakeFs fs;
    fs.dirs["/sounds"] = true;
    SoundUpload u;
    TEST_ASSERT_NULL(u.begin(fs, *gLib, "sad", "Moan.WAV", false));
    TEST_ASSERT_TRUE(fs.dirs.count("/sounds/sad"));          // made the folder
    TEST_ASSERT_EQUAL_STRING(sound_upload::kTempPath, fs.open.c_str());
    sendAll(u);
    TEST_ASSERT_NULL(u.end());
    TEST_ASSERT_EQUAL_STRING("/sounds/sad/Moan.wav", u.dest());
    TEST_ASSERT_EQUAL(5, (int)fs.files["/sounds/sad/Moan.wav"].size());
    TEST_ASSERT_FALSE(fs.exists(sound_upload::kTempPath));
    TEST_ASSERT_EQUAL(5, (int)u.bytes());
}

void test_the_top_level_and_a_missing_root() {
    FakeFs fs;  // no /sounds yet
    SoundUpload u;
    TEST_ASSERT_NULL(u.begin(fs, *gLib, "", "ack.mp3", false));
    TEST_ASSERT_TRUE(fs.dirs.count("/sounds"));
    sendAll(u);
    TEST_ASSERT_NULL(u.end());
    TEST_ASSERT_TRUE(fs.files.count("/sounds/ack.mp3"));
    TEST_ASSERT_NULL(u.begin(fs, *gLib, nullptr, "ack2.mp3", false));  // null folder = top
}

void test_names_the_library_wouldnt_take_are_refused() {
    FakeFs fs;
    SoundUpload u;
    TEST_ASSERT_EQUAL_STRING("Only MP3 and WAV files can be sounds.", u.begin(fs, *gLib, "", "song.ogg", false));
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, "", "noending", false));
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, "", "", false));
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, "", nullptr, false));
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, "", "._beep.mp3", false));   // macOS litter
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, "", ".mp3", false));
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, ".hidden", "a.mp3", false));
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, "a/b", "a.mp3", false));      // one level only
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, "", "what?.mp3", false));
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, "", "a\\b.mp3", false));
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, "dots.", "a.mp3", false));    // FAT drops it
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, "", "space .mp3", false));
    // 47 characters fit, 48 don't; folders 31 and 32.
    std::string n47(47, 'x'), f31(31, 'f');
    TEST_ASSERT_NULL(u.begin(fs, *gLib, f31.c_str(), (n47 + ".mp3").c_str(), false));
    u.abort();
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, "", (n47 + "x.mp3").c_str(), false));
    TEST_ASSERT_NOT_NULL(u.begin(fs, *gLib, (f31 + "f").c_str(), "a.mp3", false));
    TEST_ASSERT_TRUE(fs.files.count(sound_upload::kTempPath) == 0 || fs.open.empty());
}

void test_a_refused_upload_writes_nothing_and_end_says_why() {
    FakeFs fs;
    SoundUpload u;
    const char *why = u.begin(fs, *gLib, "", "song.ogg", false);
    sendAll(u);
    TEST_ASSERT_EQUAL_PTR(why, u.end());
    TEST_ASSERT_EQUAL_PTR(why, u.refusal());
    TEST_ASSERT_TRUE(fs.files.empty());
}

void test_an_existing_sound_needs_replace_even_with_another_ending() {
    FakeFs fs;
    fs.files["/sounds/beep.mp3"] = "old";
    SoundUpload u;
    TEST_ASSERT_EQUAL_STRING("There's already a sound by that name.", u.begin(fs, *gLib, "", "BEEP.wav", false));
    TEST_ASSERT_NULL(u.begin(fs, *gLib, "", "BEEP.wav", true));
    sendAll(u);
    TEST_ASSERT_NULL(u.end());
    TEST_ASSERT_FALSE(fs.files.count("/sounds/beep.mp3"));    // the old file went
    TEST_ASSERT_TRUE(fs.files.count("/sounds/BEEP.wav"));
}

void test_replacing_with_the_same_ending_overwrites() {
    FakeFs fs;
    fs.files["/sounds/happy/chirp.wav"] = "old";
    SoundUpload u;
    TEST_ASSERT_NULL(u.begin(fs, *gLib, "happy", "chirp.wav", true));
    sendAll(u);
    TEST_ASSERT_NULL(u.end());
    TEST_ASSERT_EQUAL(5, (int)fs.files["/sounds/happy/chirp.wav"].size());
}

void test_a_file_the_library_didnt_list_is_still_in_the_way() {
    FakeFs fs;
    fs.files["/sounds/ghost.mp3"] = "x";
    SoundUpload u;
    TEST_ASSERT_EQUAL_STRING("There's already a file by that name.", u.begin(fs, *gLib, "", "ghost.mp3", false));
    TEST_ASSERT_NULL(u.begin(fs, *gLib, "", "ghost.mp3", true));
}

void test_a_full_library_takes_only_replacements() {
    SoundLibrary *full = new SoundLibrary();
    char name[16];
    for (int i = 0; i < SoundLibrary::kMaxSounds; i++) {
        snprintf(name, sizeof(name), "s%04d.mp3", i);
        full->add("", name, 1);
    }
    full->finish();
    FakeFs fs;
    SoundUpload u;
    TEST_ASSERT_EQUAL_STRING("The library is full (1024 sounds).", u.begin(fs, *full, "", "new.mp3", false));
    TEST_ASSERT_NULL(u.begin(fs, *full, "", "s0001.wav", true));
    delete full;
}

void test_a_full_card_drops_the_temp_file() {
    FakeFs fs;
    fs.room = 4;
    SoundUpload u;
    TEST_ASSERT_NULL(u.begin(fs, *gLib, "", "big.mp3", false));
    sendAll(u);
    TEST_ASSERT_EQUAL_STRING("Couldn't write to the SD card: is it full?", u.end());
    TEST_ASSERT_TRUE(fs.files.empty());
}

void test_an_interrupted_upload_leaves_the_library_as_it_was() {
    FakeFs fs;
    fs.files["/sounds/beep.mp3"] = "old";
    SoundUpload u;
    TEST_ASSERT_NULL(u.begin(fs, *gLib, "", "beep.mp3", true));
    u.write(kData, 2);
    u.abort();
    TEST_ASSERT_EQUAL_STRING("The upload was interrupted.", u.end());
    TEST_ASSERT_EQUAL_STRING("old", fs.files["/sounds/beep.mp3"].c_str());
    TEST_ASSERT_FALSE(fs.files.count(sound_upload::kTempPath));
    u.abort();  // twice is harmless
}

void test_card_failures() {
    FakeFs fs;
    SoundUpload u;
    fs.failOpen = true;
    TEST_ASSERT_EQUAL_STRING("Couldn't write to the SD card: is one fitted?", u.begin(fs, *gLib, "", "a.mp3", false));
    fs.failOpen = false;
    fs.failMkdir = true;
    TEST_ASSERT_EQUAL_STRING("Couldn't make the folder on the SD card.", u.begin(fs, *gLib, "new", "a.mp3", false));
    fs.failMkdir = false;
    TEST_ASSERT_NULL(u.begin(fs, *gLib, "", "a.mp3", false));
    TEST_ASSERT_EQUAL_STRING("The file is empty.", u.end());
    TEST_ASSERT_FALSE(fs.files.count(sound_upload::kTempPath));
    fs.failRename = true;
    TEST_ASSERT_NULL(u.begin(fs, *gLib, "", "a.mp3", false));
    sendAll(u);
    TEST_ASSERT_EQUAL_STRING("Couldn't save the file on the SD card.", u.end());
    TEST_ASSERT_FALSE(fs.files.count(sound_upload::kTempPath));
    SoundUpload idle;
    TEST_ASSERT_EQUAL_STRING("No file came.", idle.end());
}

void test_a_dropped_uploads_leftover_temp_file_is_cleared() {
    FakeFs fs;
    fs.files[sound_upload::kTempPath] = "stale";
    SoundUpload u;
    TEST_ASSERT_NULL(u.begin(fs, *gLib, "", "a.mp3", false));
    TEST_ASSERT_EQUAL_STRING("", fs.files[sound_upload::kTempPath].c_str());
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_a_new_sound_lands_in_its_folder_through_a_temp_file);
    RUN_TEST(test_the_top_level_and_a_missing_root);
    RUN_TEST(test_names_the_library_wouldnt_take_are_refused);
    RUN_TEST(test_a_refused_upload_writes_nothing_and_end_says_why);
    RUN_TEST(test_an_existing_sound_needs_replace_even_with_another_ending);
    RUN_TEST(test_replacing_with_the_same_ending_overwrites);
    RUN_TEST(test_a_file_the_library_didnt_list_is_still_in_the_way);
    RUN_TEST(test_a_full_library_takes_only_replacements);
    RUN_TEST(test_a_full_card_drops_the_temp_file);
    RUN_TEST(test_an_interrupted_upload_leaves_the_library_as_it_was);
    RUN_TEST(test_card_failures);
    RUN_TEST(test_a_dropped_uploads_leftover_temp_file_is_cleared);
    delete gLib;
    return UNITY_END();
}
