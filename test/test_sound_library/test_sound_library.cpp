// test_sound_library.cpp
// The sound library (sound_library.h): which files count as sounds, names,
// lookup by name / folder / random, paths, limits; its JSON (sound_json.h);
// and the SD clock fallback (board.h sdClockForAttempt).

#include <string>
#include "arduino_mock.h"
#include "core/board.h"
#include "audio/sound_library.h"
#include "audio/sound_json.h"
#include <unity.h>

static SoundLibrary *lib;

void setUp(void) { lib = new SoundLibrary(); }
void tearDown(void) { delete lib; }

static std::string pathOf(int i) {
    char buf[SoundLibrary::kMaxPathLen];
    TEST_ASSERT_TRUE(lib->path((uint16_t)i, buf, sizeof(buf)));
    return buf;
}

void test_mp3_and_wav_are_sounds_in_any_case() {
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kAdded == lib->add("", "beep.mp3", 10));
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kAdded == lib->add("", "WHISTLE.WAV", 20));
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kAdded == lib->add("happy", "Chirp.Mp3", 30));
    TEST_ASSERT_EQUAL(3, lib->count());
    TEST_ASSERT_EQUAL(0, lib->skipped());
}

void test_other_files_are_ignored_not_skipped() {
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kIgnored == lib->add("", "readme.txt", 1));
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kIgnored == lib->add("", "noext", 1));
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kIgnored == lib->add("", ".mp3", 1));
    // macOS writes AppleDouble "._" files next to every file it copies.
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kIgnored == lib->add("", "._beep.mp3", 1));
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kIgnored == lib->add(".Trashes", "beep.mp3", 1));
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kIgnored == lib->add("", "beep.ogg", 1));
    TEST_ASSERT_EQUAL(0, lib->count());
    TEST_ASSERT_EQUAL(0, lib->skipped());
}

void test_names_too_long_are_skipped() {
    std::string longName(SoundEntry::kNameLen, 'a');   // one too many
    std::string fits(SoundEntry::kNameLen - 1, 'b');
    std::string longFolder(SoundEntry::kFolderLen, 'f');
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kTooLong == lib->add("", (longName + ".mp3").c_str(), 1));
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kAdded == lib->add("", (fits + ".mp3").c_str(), 1));
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kTooLong == lib->add(longFolder.c_str(), "x.mp3", 1));
    TEST_ASSERT_EQUAL(1, lib->count());
    TEST_ASSERT_EQUAL(2, lib->skipped());
}

void test_duplicate_names_keep_the_first() {
    lib->add("", "beep.mp3", 1);
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kDuplicate == lib->add("", "BEEP.wav", 2));
    lib->add("happy", "beep.wav", 3);   // another folder: not a duplicate
    TEST_ASSERT_EQUAL(2, lib->count());
    TEST_ASSERT_EQUAL(1, lib->skipped());
    int i = lib->find("beep");
    TEST_ASSERT_TRUE(SoundFormat::kMp3 == lib->at(i).format);
}

void test_full_library_skips_the_rest() {
    char name[16];
    for (unsigned i = 0; i < SoundLibrary::kMaxSounds; i++) {
        snprintf(name, sizeof(name), "s%u.mp3", i);
        TEST_ASSERT_TRUE(SoundLibrary::AddResult::kAdded == lib->add("", name, 1));
    }
    TEST_ASSERT_TRUE(SoundLibrary::AddResult::kFull == lib->add("", "extra.mp3", 1));
    TEST_ASSERT_EQUAL(SoundLibrary::kMaxSounds, lib->count());
    TEST_ASSERT_EQUAL(1, lib->skipped());
}

void test_finish_sorts_top_level_first_then_by_folder_and_name() {
    lib->add("sad", "moan.wav", 1);
    lib->add("", "zap.mp3", 1);
    lib->add("Happy", "chirp.mp3", 1);
    lib->add("", "Beep.mp3", 1);
    lib->add("happy", "Alarm.mp3", 1);   // folder names compare case-insensitively
    lib->finish();
    TEST_ASSERT_EQUAL_STRING("Beep", lib->at(0).name);
    TEST_ASSERT_EQUAL_STRING("zap", lib->at(1).name);
    TEST_ASSERT_EQUAL_STRING("Alarm", lib->at(2).name);
    TEST_ASSERT_EQUAL_STRING("chirp", lib->at(3).name);
    TEST_ASSERT_EQUAL_STRING("moan", lib->at(4).name);
}

void test_find_by_name_and_folder_ignoring_case() {
    lib->add("", "beep.mp3", 1);
    lib->add("happy", "chirp.wav", 1);
    lib->finish();
    TEST_ASSERT_EQUAL_STRING("beep", lib->at(lib->find("BEEP")).name);
    TEST_ASSERT_EQUAL_STRING("chirp", lib->at(lib->find("Happy/Chirp")).name);
    TEST_ASSERT_EQUAL(-1, lib->find("chirp"));         // not at the top level
    TEST_ASSERT_EQUAL(-1, lib->find("sad/chirp"));
    TEST_ASSERT_EQUAL(-1, lib->find("happy/"));
    TEST_ASSERT_EQUAL(-1, lib->find(""));
    TEST_ASSERT_EQUAL(-1, lib->find(nullptr));
    std::string longFolder(SoundEntry::kFolderLen, 'f');
    TEST_ASSERT_EQUAL(-1, lib->find((longFolder + "/x").c_str()));
}

void test_a_folder_name_plays_a_random_sound_from_it() {
    lib->add("happy", "a.mp3", 1);
    lib->add("", "top.mp3", 1);
    lib->add("happy", "b.mp3", 1);
    lib->add("happy", "c.mp3", 1);
    lib->add("sad", "d.mp3", 1);
    lib->finish();
    TEST_ASSERT_EQUAL_STRING("a", lib->at(lib->find("happy", 0)).name);
    TEST_ASSERT_EQUAL_STRING("b", lib->at(lib->find("happy", 1)).name);
    TEST_ASSERT_EQUAL_STRING("c", lib->at(lib->find("HAPPY", 2)).name);
    TEST_ASSERT_EQUAL_STRING("a", lib->at(lib->find("happy", 3)).name);   // wraps
    TEST_ASSERT_EQUAL_STRING("d", lib->at(lib->find("sad", 12345)).name);
    TEST_ASSERT_EQUAL(-1, lib->find("angry", 0));
}

void test_a_top_level_sound_wins_over_a_folder_of_the_same_name() {
    lib->add("happy", "a.mp3", 1);
    lib->add("", "happy.wav", 1);
    lib->finish();
    int i = lib->find("happy", 0);
    TEST_ASSERT_EQUAL_STRING("", lib->at(i).folder);
    TEST_ASSERT_EQUAL_STRING("happy", lib->at(i).name);
}

void test_paths() {
    lib->add("", "beep.MP3", 1);
    lib->add("happy", "chirp.wav", 1);
    lib->finish();
    TEST_ASSERT_EQUAL_STRING("/sounds/beep.mp3", pathOf(lib->find("beep")).c_str());
    TEST_ASSERT_EQUAL_STRING("/sounds/happy/chirp.wav", pathOf(lib->find("happy/chirp")).c_str());
    char small[8];
    TEST_ASSERT_FALSE(lib->path(0, small, sizeof(small)));
    TEST_ASSERT_FALSE(lib->path(5, small, sizeof(small)));
}

void test_longest_path_fits_kMaxPathLen() {
    std::string folder(SoundEntry::kFolderLen - 1, 'f');
    std::string name(SoundEntry::kNameLen - 1, 'n');
    lib->add(folder.c_str(), (name + ".wav").c_str(), 1);
    char buf[SoundLibrary::kMaxPathLen];
    TEST_ASSERT_TRUE(lib->path(0, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL(SoundLibrary::kMaxPathLen - 1, strlen(buf));
}

void test_clear_empties_the_library() {
    lib->add("", "beep.mp3", 1);
    lib->add("", "beep.wav", 1);
    lib->clear();
    TEST_ASSERT_EQUAL(0, lib->count());
    TEST_ASSERT_EQUAL(0, lib->skipped());
    lib->noteSkipped();
    TEST_ASSERT_EQUAL(1, lib->skipped());
}

void test_folders_are_listed_empty_or_not() {
    TEST_ASSERT_TRUE(lib->addFolder("sad"));
    lib->add("Happy", "chirp.wav", 1);        // a sound's folder is listed too
    TEST_ASSERT_TRUE(lib->addFolder("happy"));  // already there, as "Happy"
    TEST_ASSERT_FALSE(lib->addFolder(""));
    TEST_ASSERT_FALSE(lib->addFolder(".hidden"));
    TEST_ASSERT_FALSE(lib->addFolder("a/b"));
    TEST_ASSERT_FALSE(lib->addFolder(std::string(32, 'f').c_str()));
    lib->finish();
    TEST_ASSERT_EQUAL(2, lib->folderCount());
    TEST_ASSERT_EQUAL_STRING("Happy", lib->folderAt(0));   // sorted, first spelling kept
    TEST_ASSERT_EQUAL_STRING("sad", lib->folderAt(1));
    TEST_ASSERT_EQUAL_STRING("", lib->folderAt(9));
    TEST_ASSERT_EQUAL_STRING("Happy", lib->folderNamed("HAPPY"));
    TEST_ASSERT_NULL(lib->folderNamed("glad"));
    TEST_ASSERT_NULL(lib->folderNamed(nullptr));
    TEST_ASSERT_EQUAL(1, lib->soundsIn("happy"));
    TEST_ASSERT_EQUAL(0, lib->soundsIn("sad"));
    TEST_ASSERT_EQUAL(0, lib->soundsIn(nullptr));
    lib->clear();
    TEST_ASSERT_EQUAL(0, lib->folderCount());
}

void test_only_an_empty_folder_is_removed() {
    lib->addFolder("sad");
    lib->addFolder("tmp");
    lib->add("happy", "chirp.wav", 1);
    TEST_ASSERT_FALSE(lib->removeFolder("happy"));
    TEST_ASSERT_FALSE(lib->removeFolder("glad"));
    TEST_ASSERT_TRUE(lib->removeFolder("SAD"));
    TEST_ASSERT_EQUAL(2, lib->folderCount());
    TEST_ASSERT_EQUAL_STRING("tmp", lib->folderAt(0));
    TEST_ASSERT_EQUAL_STRING("happy", lib->folderAt(1));
}

void test_folders_stop_at_kMaxFolders() {
    char name[8];
    for (int i = 0; i < SoundLibrary::kMaxFolders; i++) {
        snprintf(name, sizeof(name), "f%03d", i);
        TEST_ASSERT_TRUE(lib->addFolder(name));
    }
    TEST_ASSERT_FALSE(lib->addFolder("onemore"));
    TEST_ASSERT_EQUAL(SoundLibrary::kMaxFolders, lib->folderCount());
}

void test_set_folder_moves_a_sound_into_a_listed_folder() {
    lib->addFolder("Sad");
    lib->add("", "beep.mp3", 1);
    lib->finish();
    TEST_ASSERT_FALSE(lib->setFolder(0, "glad"));    // not a folder
    TEST_ASSERT_FALSE(lib->setFolder(5, "sad"));
    TEST_ASSERT_FALSE(lib->setFolder(0, nullptr));
    TEST_ASSERT_TRUE(lib->setFolder(0, "sad"));
    TEST_ASSERT_EQUAL_STRING("Sad", lib->at(0).folder);  // the listed spelling
    TEST_ASSERT_TRUE(lib->setFolder(0, ""));
    TEST_ASSERT_EQUAL_STRING("", lib->at(0).folder);
}

void test_json_lists_every_sound() {
    lib->add("happy", "chirp.wav", 2048, 1500);
    lib->add("", "be\"ep.mp3", 10);
    lib->add("", "x.txt", 1);
    lib->add("", "x.wav", 1);
    lib->add("", "X.mp3", 1);   // duplicate: skipped
    lib->addFolder("empty");
    lib->finish();
    String json = buildSoundsJson(lib);
    TEST_ASSERT_EQUAL_STRING(
        "{\"available\":true,\"root\":\"/sounds\",\"count\":3,\"skipped\":1,"
        "\"folders\":[\"empty\",\"happy\"],\"sounds\":["
        "{\"folder\":\"\",\"name\":\"be\\\"ep\",\"format\":\"mp3\",\"bytes\":10,\"duration_ms\":null},"
        "{\"folder\":\"\",\"name\":\"x\",\"format\":\"wav\",\"bytes\":1,\"duration_ms\":null},"
        "{\"folder\":\"happy\",\"name\":\"chirp\",\"format\":\"wav\",\"bytes\":2048,\"duration_ms\":1500}]}",
        json.c_str());
}

void test_json_without_native_audio() {
    TEST_ASSERT_EQUAL_STRING(
        "{\"available\":false,\"root\":\"/sounds\",\"count\":0,\"skipped\":0,\"folders\":[],\"sounds\":[]}",
        buildSoundsJson(nullptr).c_str());
}

void test_sd_clock_falls_back_on_the_last_tries() {
    // V1 (this env) has no native audio: 4 MHz on every try.
    TEST_ASSERT_EQUAL(0, AMIDALA_HAS_NATIVE_AUDIO);
    for (int a = 1; a <= kSdInitAttempts; a++)
        TEST_ASSERT_EQUAL_UINT32(SD_SPI_SAFE_HZ, sdClockForAttempt(a));
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_mp3_and_wav_are_sounds_in_any_case);
    RUN_TEST(test_other_files_are_ignored_not_skipped);
    RUN_TEST(test_names_too_long_are_skipped);
    RUN_TEST(test_duplicate_names_keep_the_first);
    RUN_TEST(test_full_library_skips_the_rest);
    RUN_TEST(test_finish_sorts_top_level_first_then_by_folder_and_name);
    RUN_TEST(test_find_by_name_and_folder_ignoring_case);
    RUN_TEST(test_a_folder_name_plays_a_random_sound_from_it);
    RUN_TEST(test_a_top_level_sound_wins_over_a_folder_of_the_same_name);
    RUN_TEST(test_paths);
    RUN_TEST(test_longest_path_fits_kMaxPathLen);
    RUN_TEST(test_clear_empties_the_library);
    RUN_TEST(test_folders_are_listed_empty_or_not);
    RUN_TEST(test_only_an_empty_folder_is_removed);
    RUN_TEST(test_folders_stop_at_kMaxFolders);
    RUN_TEST(test_set_folder_moves_a_sound_into_a_listed_folder);
    RUN_TEST(test_json_lists_every_sound);
    RUN_TEST(test_json_without_native_audio);
    RUN_TEST(test_sd_clock_falls_back_on_the_last_tries);
    return UNITY_END();
}
