// Tests for firmware updates over CAN (can_update.h): staging an upload
// (StagedImage) and sending it through PunderCAN's Updater (CanUpdate), and
// the update's part of the Network page's JSON (network_json.h).
//
// The end-to-end tests put Amidala's real node (AmidalaNode) and a board
// (SmallNode with PunderCAN's Updatee and a memory sink) on an in-memory
// bus. The Updater's and Updatee's own behaviour (timeouts, rollbacks,
// refusals) is PunderCAN's and tested there; these check Amidala's glue.
#include <unity.h>
#include <string.h>
#include <string>
#include <vector>

#include "arduino_mock.h"
#include "can/can_update.h"
#include "web/network_json.h"
#include "punder_can/static_node.h"
#include "punder_can/updatee.h"

using punder_can::AppDescriptor;
using punder_can::NodeInfo;
using UResult = punder_can::Updater::Result;
using UState = punder_can::Updater::State;

void setUp() {}
void tearDown() {}

PUNDERCAN_APP_DESCRIPTOR(kDpsOld, "com.punderworks.droidpowersense", 1, 0, 99, 1, 2, 0, 0x1111);
PUNDERCAN_APP_DESCRIPTOR(kDpsNew, "com.punderworks.droidpowersense", 1, 0, 99, 1, 3, 0, 0x2222);
PUNDERCAN_APP_DESCRIPTOR(kBody, "com.punderworks.body", 1, 0, 3, 2, 0, 0, 0x3333);

// An image of `size` bytes with the descriptor `copies` times at 0x120.
static std::vector<uint8_t> imageWith(const AppDescriptor *d, size_t size, int copies = 1) {
  std::vector<uint8_t> img(size);
  for (size_t i = 0; i < size; i++) img[i] = (uint8_t)(i * 29 + 5);
  for (int c = 0; d && c < copies; c++) memcpy(&img[0x120 + c * 96], d, sizeof(*d));
  return img;
}

// Uploads `img` in browser-sized chunks; returns end()'s verdict.
static const char *stage(StagedImage &s, const std::vector<uint8_t> &img, size_t chunk = 1436) {
  s.begin();
  for (size_t off = 0; off < img.size(); off += chunk)
    s.append(img.data() + off, img.size() - off < chunk ? img.size() - off : chunk);
  return s.end();
}

// ---- StagedImage ------------------------------------------------------------

static void test_an_image_with_one_descriptor_is_staged() {
  StagedImage s;
  std::vector<uint8_t> img = imageWith(&kDpsNew, 5000);
  TEST_ASSERT_NULL(stage(s, img));
  TEST_ASSERT_TRUE(s.ready());
  TEST_ASSERT_EQUAL_UINT32(5000, s.size());
  TEST_ASSERT_EQUAL_STRING("com.punderworks.droidpowersense", s.descriptor().board);
  TEST_ASSERT_EQUAL_UINT8(3, s.descriptor().swMinor);
  // Served back exactly as uploaded.
  std::vector<uint8_t> back(5000);
  for (uint32_t off = 0; off < 5000;) {
    int32_t n = s.read(off, back.data() + off, 256);
    TEST_ASSERT_GREATER_THAN(0, n);
    off += (uint32_t)n;
  }
  TEST_ASSERT_EQUAL_MEMORY(img.data(), back.data(), 5000);
  uint8_t b;
  TEST_ASSERT_EQUAL_INT32(0, s.read(5000, &b, 1));  // the end
  TEST_ASSERT_EQUAL_INT32(-1, s.read(5001, &b, 1));
}

static void test_an_image_without_a_descriptor_is_refused_and_freed() {
  StagedImage s;
  const char *why = stage(s, imageWith(nullptr, 4000));
  TEST_ASSERT_NOT_NULL(why);
  TEST_ASSERT_NOT_NULL(strstr(why, "app descriptor"));
  TEST_ASSERT_FALSE(s.ready());
  TEST_ASSERT_EQUAL_UINT32(0, s.size());
  uint8_t b;
  TEST_ASSERT_EQUAL_INT32(-1, s.read(0, &b, 1));
}

static void test_an_image_with_two_descriptors_is_refused() {
  StagedImage s;
  TEST_ASSERT_NOT_NULL(stage(s, imageWith(&kDpsNew, 4000, 2)));
  TEST_ASSERT_FALSE(s.ready());
}

static void test_an_empty_upload_is_refused() {
  StagedImage s;
  s.begin();
  TEST_ASSERT_EQUAL_STRING("the file is empty", s.end());
}

static void test_end_without_an_upload_is_refused() {
  StagedImage s;
  TEST_ASSERT_NOT_NULL(s.end());
}

static void test_an_image_over_4_mb_is_refused() {
  StagedImage s;
  std::vector<uint8_t> chunk(64 * 1024, 0xAB);
  s.begin();
  for (uint32_t n = 0; n <= StagedImage::kMaxSize; n += (uint32_t)chunk.size()) s.append(chunk.data(), chunk.size());
  const char *why = s.end();
  TEST_ASSERT_NOT_NULL(why);
  TEST_ASSERT_NOT_NULL(strstr(why, "4 MB"));
  TEST_ASSERT_FALSE(s.ready());
}

// Counts reallocations, and fails them on demand.
static int sReallocs = 0;
static bool sFailRealloc = false;
static size_t sLastSize = 0;
static void *countingRealloc(void *p, size_t n) {
  if (sFailRealloc) return nullptr;
  sReallocs++;
  sLastSize = n;
  return realloc(p, n);
}

static void test_the_block_doubles_as_the_upload_grows() {
  sReallocs = 0;
  sFailRealloc = false;
  StagedImage s(countingRealloc, free);
  // 1.5 MB: 512 KB, 1 MB, 2 MB.
  TEST_ASSERT_NULL(stage(s, imageWith(&kDpsNew, 1536 * 1024), 4096));
  TEST_ASSERT_EQUAL_INT(3, sReallocs);
  TEST_ASSERT_EQUAL_size_t(2048 * 1024, sLastSize);
}

static void test_out_of_memory_refuses_the_upload() {
  sFailRealloc = true;
  StagedImage s(countingRealloc, free);
  const char *why = stage(s, imageWith(&kDpsNew, 3000));
  sFailRealloc = false;
  TEST_ASSERT_NOT_NULL(why);
  TEST_ASSERT_NOT_NULL(strstr(why, "memory"));
  TEST_ASSERT_FALSE(s.ready());
}

static void test_each_staged_image_gets_a_new_two_character_path() {
  StagedImage s;
  TEST_ASSERT_NULL(stage(s, imageWith(&kDpsNew, 3000)));
  std::string first = s.path();
  TEST_ASSERT_EQUAL_size_t(2, first.size());
  TEST_ASSERT_EQUAL_CHAR('f', first[0]);
  TEST_ASSERT_NULL(stage(s, imageWith(&kDpsNew, 3000)));
  TEST_ASSERT_TRUE(first != s.path());
  TEST_ASSERT_EQUAL_size_t(2, strlen(s.path()));
}

static void test_a_new_upload_drops_the_staged_image() {
  StagedImage s;
  TEST_ASSERT_NULL(stage(s, imageWith(&kDpsNew, 3000)));
  s.begin();
  TEST_ASSERT_FALSE(s.ready());
  TEST_ASSERT_EQUAL_UINT32(0, s.size());
}

// ---- CanUpdate on a bus -----------------------------------------------------

// Two nodes on one in-memory bus: a frame one sends reaches the other.
struct Port : punder_can::CanBus {
  std::vector<CanardCANFrame> out;
  bool send(const CanardCANFrame &f) override {
    out.push_back(f);
    return true;
  }
};

struct MemSink : punder_can::FirmwareSink {
  std::vector<uint8_t> data;
  int restarts = 0;
  const char *unusableReason() const override { return nullptr; }
  uint32_t capacity() const override { return 1 << 20; }
  bool begin(uint32_t) override {
    data.clear();
    return true;
  }
  bool write(uint32_t, const uint8_t *d, uint16_t len) override {
    data.insert(data.end(), d, d + len);
    return true;
  }
  bool finish(uint8_t) override { return true; }
  void abort() override {}
  void restart() override { restarts++; }
};

struct Rig {
  punder_can::AmidalaNode amidala;
  punder_can::SmallNode board;
  CanUpdate update;
  punder_can::Updatee updatee;
  MemSink sink;
  Port pa, pb;
  uint32_t now = 1000;
  int handledRestarts = 0;
  uint32_t bootAtMs = 0;
  bool updateeRuns = true;  // false: the board accepts but never reads

  Rig() {
    TEST_ASSERT_TRUE(update.attach(amidala));
    TEST_ASSERT_TRUE(updatee.attach(board, sink));
    board.setIdentity(punder_can::identityFrom(kDpsOld, 1));
    amidala.start(10, &pa, now);
    board.start(61, &pb, now);
    run(now + 5000);  // both online, the board identified
    TEST_ASSERT_EQUAL(NodeInfo::Info::kKnown, amidala.find(61)->info);
  }

  void deliver(uint32_t t) {
    for (int guard = 0; guard < 1000 && (!pa.out.empty() || !pb.out.empty()); guard++) {
      std::vector<CanardCANFrame> a, b;
      a.swap(pa.out);
      b.swap(pb.out);
      for (const CanardCANFrame &f : a) board.onFrame(f, t);
      for (const CanardCANFrame &f : b) amidala.onFrame(f, t);
    }
  }

  void run(uint32_t to) {
    for (uint32_t t = now + 10; t <= to; t += 10) {
      amidala.tick(t);
      board.tick(t);
      deliver(t);
      if (updateeRuns) updatee.tick(t);
      update.tick(t);
      // The board's restart: off the bus, then back with the new image.
      if (sink.restarts > handledRestarts) {
        handledRestarts = sink.restarts;
        board.stop();
        bootAtMs = t + 500;
      }
      if (bootAtMs && t >= bootAtMs) {
        bootAtMs = 0;
        board.setIdentity(punder_can::identityFrom(kDpsNew, 1));
        board.start(61, &pb, t);
      }
      deliver(t);
    }
    now = to;
  }

  void stageImage(const std::vector<uint8_t> &img) {
    TEST_ASSERT_NULL(update.beginUpload());
    update.uploadChunk(img.data(), img.size());
    TEST_ASSERT_NULL(update.endUpload());
  }
};

static void test_a_staged_image_updates_the_board_it_fits() {
  Rig r;
  std::vector<uint8_t> img = imageWith(&kDpsNew, 3000);
  r.stageImage(img);
  TEST_ASSERT_TRUE(r.update.fits(*r.amidala.find(61)));
  TEST_ASSERT_EQUAL(UResult::kNone, r.update.start(61, r.now));
  TEST_ASSERT_TRUE(r.update.busy());
  r.run(r.now + 15000);
  TEST_ASSERT_EQUAL_INT(1, r.sink.restarts);
  TEST_ASSERT_EQUAL_MEMORY(img.data(), r.sink.data.data(), img.size());
  TEST_ASSERT_EQUAL(UState::kSettling, r.update.updater().state());
  // Busy through the settle, while the board could still roll back.
  TEST_ASSERT_TRUE(r.update.busy());
  r.run(r.now + punder_can::Updater::kSettleMs + 1000);
  TEST_ASSERT_EQUAL(UState::kDone, r.update.updater().state());
  TEST_ASSERT_EQUAL(UResult::kOk, r.update.updater().result());
  TEST_ASSERT_FALSE(r.update.busy());
}

static void test_the_image_cant_be_replaced_or_cleared_while_busy() {
  Rig r;
  r.stageImage(imageWith(&kDpsNew, 3000));
  TEST_ASSERT_EQUAL(UResult::kNone, r.update.start(61, r.now));
  TEST_ASSERT_NOT_NULL(r.update.beginUpload());
  TEST_ASSERT_FALSE(r.update.clearImage());
  TEST_ASSERT_TRUE(r.update.image().ready());
}

static void test_an_image_for_another_board_isnt_sent() {
  Rig r;
  r.stageImage(imageWith(&kBody, 3000));
  TEST_ASSERT_FALSE(r.update.fits(*r.amidala.find(61)));
  TEST_ASSERT_EQUAL(UResult::kWrongBoard, r.update.start(61, r.now));
  TEST_ASSERT_FALSE(r.update.busy());
}

static void test_nothing_staged_or_no_such_node_isnt_started() {
  Rig r;
  TEST_ASSERT_EQUAL(UResult::kNoDescriptor, r.update.start(61, r.now));
  r.stageImage(imageWith(&kDpsNew, 3000));
  TEST_ASSERT_EQUAL(UResult::kNoTarget, r.update.start(77, r.now));
  TEST_ASSERT_FALSE(r.update.busy());
}

static void test_clear_frees_the_image_when_idle() {
  Rig r;
  r.stageImage(imageWith(&kDpsNew, 3000));
  TEST_ASSERT_TRUE(r.update.clearImage());
  TEST_ASSERT_FALSE(r.update.image().ready());
  TEST_ASSERT_FALSE(r.update.fits(*r.amidala.find(61)));
}

// ---- JSON ---------------------------------------------------------------------

static bool has(const String &s, const char *needle) { return strstr(s.c_str(), needle) != nullptr; }

static void test_network_json_without_an_update_object_is_unchanged() {
  Rig r;
  NetworkInfo info;
  info.enabled = true;
  String json = buildNetworkJson(r.amidala, info);
  TEST_ASSERT_FALSE(has(json, "\"update\""));
  TEST_ASSERT_FALSE(has(json, "\"fits\""));
}

static void test_network_json_shows_nothing_staged() {
  Rig r;
  NetworkInfo info;
  info.enabled = true;
  info.update = &r.update;
  String json = buildNetworkJson(r.amidala, info);
  TEST_ASSERT_TRUE(has(json, "\"fits\":false"));
  TEST_ASSERT_TRUE(has(json, "\"update\":{\"busy\":false,\"state\":\"idle\",\"result\":\"none\""));
  TEST_ASSERT_TRUE(has(json, "\"image\":null}}"));
}

static void test_network_json_shows_the_staged_image_and_the_boards_it_fits() {
  Rig r;
  r.stageImage(imageWith(&kDpsNew, 3000));
  NetworkInfo info;
  info.enabled = true;
  info.update = &r.update;
  String json = buildNetworkJson(r.amidala, info);
  TEST_ASSERT_TRUE(has(json, "\"id\":61,"));
  TEST_ASSERT_TRUE(has(json, "\"fits\":true"));
  TEST_ASSERT_TRUE(has(json, "\"image\":{\"board\":\"com.punderworks.droidpowersense\",\"hw\":\"1.0-1.99\","
                             "\"sw\":\"1.3.0\",\"vcs\":\"00002222\",\"size\":3000}}}"));
}

static void test_network_json_shows_progress_while_sending() {
  Rig r;
  r.stageImage(imageWith(&kDpsNew, 30000));
  TEST_ASSERT_EQUAL(UResult::kNone, r.update.start(61, r.now));
  r.run(r.now + 300);
  NetworkInfo info;
  info.enabled = true;
  info.update = &r.update;
  String json = buildNetworkJson(r.amidala, info);
  TEST_ASSERT_TRUE(has(json, "\"busy\":true"));
  TEST_ASSERT_TRUE(has(json, "\"target\":61"));
  TEST_ASSERT_TRUE(has(json, "\"size\":30000"));
}

static void test_network_json_says_when_the_board_handed_off_to_its_bootloader() {
  Rig r;
  r.stageImage(imageWith(&kDpsNew, 3000));
  NetworkInfo info;
  info.enabled = true;
  info.update = &r.update;
  TEST_ASSERT_NOT_NULL(strstr(buildNetworkJson(r.amidala, info).c_str(), "\"handed_off\":false"));
  // The board accepts, then restarts before its first read, as the STM32
  // bridge's application does to hand over to its bootloader.
  r.updateeRuns = false;
  TEST_ASSERT_EQUAL(UResult::kNone, r.update.start(61, r.now));
  r.run(r.now + 100);
  TEST_ASSERT_EQUAL(UState::kTransferring, r.update.updater().state());
  r.board.stop();
  r.run(r.now + 200);
  r.board.start(61, &r.pb, r.now);
  r.run(r.now + 2000);
  TEST_ASSERT_TRUE(r.update.updater().handedOff());
  TEST_ASSERT_TRUE(r.update.busy());
  TEST_ASSERT_NOT_NULL(strstr(buildNetworkJson(r.amidala, info).c_str(), "\"handed_off\":true"));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_an_image_with_one_descriptor_is_staged);
  RUN_TEST(test_an_image_without_a_descriptor_is_refused_and_freed);
  RUN_TEST(test_an_image_with_two_descriptors_is_refused);
  RUN_TEST(test_an_empty_upload_is_refused);
  RUN_TEST(test_end_without_an_upload_is_refused);
  RUN_TEST(test_an_image_over_4_mb_is_refused);
  RUN_TEST(test_the_block_doubles_as_the_upload_grows);
  RUN_TEST(test_out_of_memory_refuses_the_upload);
  RUN_TEST(test_each_staged_image_gets_a_new_two_character_path);
  RUN_TEST(test_a_new_upload_drops_the_staged_image);
  RUN_TEST(test_a_staged_image_updates_the_board_it_fits);
  RUN_TEST(test_the_image_cant_be_replaced_or_cleared_while_busy);
  RUN_TEST(test_an_image_for_another_board_isnt_sent);
  RUN_TEST(test_nothing_staged_or_no_such_node_isnt_started);
  RUN_TEST(test_clear_frees_the_image_when_idle);
  RUN_TEST(test_network_json_without_an_update_object_is_unchanged);
  RUN_TEST(test_network_json_shows_nothing_staged);
  RUN_TEST(test_network_json_shows_the_staged_image_and_the_boards_it_fits);
  RUN_TEST(test_network_json_shows_progress_while_sending);
  RUN_TEST(test_network_json_says_when_the_board_handed_off_to_its_bootloader);
  return UNITY_END();
}
