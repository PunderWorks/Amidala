// test_sound_organize.cpp
// Unit tests for sound_organize.h: making and removing folders, and moving
// sounds between them, on the card and in the library at once. FakeFs keeps
// files and folders by path, ignoring case like FAT.

#include <map>
#include <set>
#include <string>
#include <strings.h>
#include "audio/sound_organize.h"
#include <unity.h>

struct CaseLess {
    bool operator()(const std::string &a, const std::string &b) const { return strcasecmp(a.c_str(), b.c_str()) < 0; }
};

struct FakeFs : SoundFs {
    std::set<std::string, CaseLess> files, dirs;
    std::set<std::string, CaseLess> busyDirs;  // hold files the library doesn't list
    bool failMkdir = false, failRename = false;

    bool exists(const char *p) override { return files.count(p) || dirs.count(p); }
    bool mkdir(const char *p) override {
        if (failMkdir) return false;
        dirs.insert(p);
        return true;
    }
    bool rmdir(const char *p) override {
        if (busyDirs.count(p)) return false;
        return dirs.erase(p) > 0;
    }
    bool openWrite(const char *) override { return false; }
    size_t write(const uint8_t *, size_t) override { return 0; }
    void close() override {}
    bool remove(const char *p) override { return files.erase(p) > 0; }
    bool rename(const char *from, const char *to) override {
        if (failRename || !files.count(from)) return false;
        files.erase(from);
        files.insert(to);
        return true;
    }
};

static SoundLibrary *gLib = nullptr;  // ~90 KB: too big for the stack
static FakeFs *gFs = nullptr;

// /sounds/beep.mp3, /sounds/Happy/chirp.wav, and an empty /sounds/sad.
void setUp() {
    if (!gLib) gLib = new SoundLibrary();
    delete gFs;
    gFs = new FakeFs();
    gLib->clear();
    gFs->dirs = {"/sounds", "/sounds/Happy", "/sounds/sad"};
    gFs->files = {"/sounds/beep.mp3", "/sounds/Happy/chirp.wav"};
    gLib->add("", "beep.mp3", 1);
    gLib->add("Happy", "chirp.wav", 1);
    gLib->addFolder("sad");
    gLib->finish();
}
void tearDown() {}

using namespace sound_organize;

void test_make_an_empty_folder() {
    TEST_ASSERT_NULL(makeFolder(*gFs, *gLib, "mad"));
    TEST_ASSERT_TRUE(gFs->dirs.count("/sounds/mad"));
    TEST_ASSERT_EQUAL_STRING("mad", gLib->folderAt(1));   // Happy, mad, sad
    TEST_ASSERT_EQUAL(3, gLib->folderCount());
}

void test_make_folder_refusals() {
    TEST_ASSERT_EQUAL_STRING("There's already a folder by that name.", makeFolder(*gFs, *gLib, "HAPPY"));
    TEST_ASSERT_EQUAL_STRING("Give the folder a name.", makeFolder(*gFs, *gLib, ""));
    TEST_ASSERT_NOT_NULL(makeFolder(*gFs, *gLib, ".x"));
    TEST_ASSERT_NOT_NULL(makeFolder(*gFs, *gLib, "a/b"));
    gFs->files.insert("/sounds/notes");                  // a file, not a sound
    TEST_ASSERT_EQUAL_STRING("There's already a file by that name.", makeFolder(*gFs, *gLib, "notes"));
    gFs->failMkdir = true;
    TEST_ASSERT_EQUAL_STRING("Couldn't make the folder on the SD card.", makeFolder(*gFs, *gLib, "mad"));
    TEST_ASSERT_NULL(gLib->folderNamed("mad"));
}

void test_make_folder_with_no_root_yet() {
    gFs->dirs.clear();
    TEST_ASSERT_NULL(makeFolder(*gFs, *gLib, "mad"));
    TEST_ASSERT_TRUE(gFs->dirs.count("/sounds"));
    TEST_ASSERT_TRUE(gFs->dirs.count("/sounds/mad"));
}

void test_make_folder_when_the_list_is_full() {
    char name[8];
    for (int i = gLib->folderCount(); i < SoundLibrary::kMaxFolders; i++) {
        snprintf(name, sizeof(name), "f%03d", i);
        gLib->addFolder(name);
    }
    TEST_ASSERT_EQUAL_STRING("That's as many folders as Amidala can list (128).", makeFolder(*gFs, *gLib, "mad"));
}

void test_remove_only_an_empty_folder() {
    TEST_ASSERT_EQUAL_STRING("Move the folder's sounds out first.", removeFolder(*gFs, *gLib, "happy"));
    TEST_ASSERT_NOT_NULL(removeFolder(*gFs, *gLib, "glad"));
    TEST_ASSERT_NOT_NULL(removeFolder(*gFs, *gLib, ""));
    TEST_ASSERT_NOT_NULL(removeFolder(*gFs, *gLib, nullptr));
    gFs->busyDirs.insert("/sounds/sad");
    TEST_ASSERT_EQUAL_STRING("Couldn't remove the folder: it may hold files that aren't sounds (hidden ones, say).",
                             removeFolder(*gFs, *gLib, "sad"));
    TEST_ASSERT_NOT_NULL(gLib->folderNamed("sad"));
    gFs->busyDirs.clear();
    TEST_ASSERT_NULL(removeFolder(*gFs, *gLib, "SAD"));
    TEST_ASSERT_FALSE(gFs->dirs.count("/sounds/sad"));
    TEST_ASSERT_NULL(gLib->folderNamed("sad"));
}

void test_move_a_sound_into_a_folder_and_back() {
    TEST_ASSERT_NULL(move(*gFs, *gLib, "beep", "SAD"));
    TEST_ASSERT_TRUE(gFs->files.count("/sounds/sad/beep.mp3"));
    TEST_ASSERT_FALSE(gFs->files.count("/sounds/beep.mp3"));
    TEST_ASSERT_TRUE(gLib->indexOf("sad", "beep") >= 0);
    TEST_ASSERT_EQUAL(-1, gLib->indexOf("", "beep"));
    TEST_ASSERT_EQUAL_STRING("sad", gLib->at(gLib->indexOf("sad", "beep")).folder);  // listed spelling
    TEST_ASSERT_NULL(move(*gFs, *gLib, "happy/chirp", ""));
    TEST_ASSERT_TRUE(gFs->files.count("/sounds/chirp.wav"));
    TEST_ASSERT_EQUAL_STRING("", gLib->at(0).folder);  // sorted: the top first
    TEST_ASSERT_EQUAL(0, gLib->soundsIn("happy"));
    TEST_ASSERT_NOT_NULL(gLib->folderNamed("happy"));  // still listed, now empty
}

void test_moving_to_where_it_is_does_nothing() {
    TEST_ASSERT_NULL(move(*gFs, *gLib, "Happy/chirp", "happy"));
    TEST_ASSERT_NULL(move(*gFs, *gLib, "beep", nullptr));
    TEST_ASSERT_TRUE(gFs->files.count("/sounds/Happy/chirp.wav"));
}

void test_move_refusals() {
    TEST_ASSERT_EQUAL_STRING("No sound named.", move(*gFs, *gLib, "", "sad"));
    TEST_ASSERT_EQUAL_STRING("No sound named.", move(*gFs, *gLib, nullptr, "sad"));
    TEST_ASSERT_NOT_NULL(move(*gFs, *gLib, "happy", "sad"));       // a folder, not a sound
    TEST_ASSERT_NOT_NULL(move(*gFs, *gLib, "ghost", "sad"));
    TEST_ASSERT_NOT_NULL(move(*gFs, *gLib, (std::string(40, 'f') + "/x").c_str(), "sad"));
    TEST_ASSERT_EQUAL_STRING("No folder by that name: rescan the card?", move(*gFs, *gLib, "beep", "glad"));
    gLib->add("sad", "beep.wav", 1);
    gLib->finish();
    TEST_ASSERT_EQUAL_STRING("There's already a sound by that name there.", move(*gFs, *gLib, "beep", "sad"));
    gFs->files.insert("/sounds/sad/chirp.wav");                    // on the card, not listed
    TEST_ASSERT_EQUAL_STRING("There's already a file by that name there.", move(*gFs, *gLib, "happy/chirp", "sad"));
    gFs->failRename = true;
    TEST_ASSERT_EQUAL_STRING("Couldn't move the file on the SD card.", move(*gFs, *gLib, "happy/chirp", ""));
    TEST_ASSERT_TRUE(gLib->indexOf("happy", "chirp") >= 0);       // the library didn't change
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_make_an_empty_folder);
    RUN_TEST(test_make_folder_refusals);
    RUN_TEST(test_make_folder_with_no_root_yet);
    RUN_TEST(test_make_folder_when_the_list_is_full);
    RUN_TEST(test_remove_only_an_empty_folder);
    RUN_TEST(test_move_a_sound_into_a_folder_and_back);
    RUN_TEST(test_moving_to_where_it_is_does_nothing);
    RUN_TEST(test_move_refusals);
    delete gFs;
    delete gLib;
    return UNITY_END();
}
