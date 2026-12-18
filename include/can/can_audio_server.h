// can_audio_server.h
// PunderCAN's audio services on Amidala's node: answers audio.Play and
// audio.Control requests, and broadcasts audio.Status. A thin adapter:
// what each request does and when Status goes out is can_audio.h, and the
// controller (src/controller.cpp) does the playing.
//
// V2 and later only (AMIDALA_HAS_CAN), like every CAN source.
#pragma once

#include "core/board.h"

#if AMIDALA_HAS_CAN

#include <stdint.h>
#include <string.h>

#include <canard.h>
#include <punderworks.audio.Control.h>
#include <punderworks.audio.Play.h>
#include <punderworks.audio.Status.h>

#include "can/can_audio.h"
#include "punder_can/node.h"

class CanAudioServer {
public:
  // Plays `ref` (a sound library reference) for node `caller`, now or after
  // the queue. Returns an audio.Play result.
  typedef uint8_t (*PlayFn)(void *ctx, uint8_t caller, const char *ref, bool queue, uint8_t token);
  // Does a Control request (op and value as sent). Returns its `ok`.
  typedef bool (*ControlFn)(void *ctx, uint8_t caller, uint8_t op, uint8_t value);

  static constexpr uint8_t kPriority = 16;  // audio.Status: "priority 16"

  // Registers both request handlers. Call once at boot, before start().
  bool attach(punder_can::Node &node, PlayFn play, ControlFn control, void *ctx) {
    fNode = &node;
    fPlay = play;
    fControl = control;
    fCtx = ctx;
    punder_can::Subscription s;
    s.type = CanardTransferTypeRequest;
    s.dataTypeId = PUNDERWORKS_AUDIO_PLAY_REQUEST_ID;
    s.signature = PUNDERWORKS_AUDIO_PLAY_REQUEST_SIGNATURE;
    s.handler = onPlay;
    s.ctx = this;
    if (!node.subscribe(s)) return false;
    s.dataTypeId = PUNDERWORKS_AUDIO_CONTROL_REQUEST_ID;
    s.signature = PUNDERWORKS_AUDIO_CONTROL_REQUEST_SIGNATURE;
    s.handler = onControl;
    return node.subscribe(s);
  }

  // Every loop: `status` is the own player's, or null when it isn't the
  // audio board (nothing is sent then).
  void tick(const can_audio::Status *status, uint32_t nowMs) {
    if (!fNode || !status) {
      fTimer.reset();
      return;
    }
    if (!fTimer.due(*status, nowMs)) return;
    punderworks_audio_Status m;
    m.state = status->state;
    m.muted = status->muted;
    m.finished_reason = status->finishedReason;
    m.volume = status->volume;
    m.queued = status->queued;
    m.playing_node = status->playingNode;
    m.playing_token = status->playingToken;
    m.finished_node = status->finishedNode;
    m.finished_token = status->finishedToken;
    uint8_t buf[PUNDERWORKS_AUDIO_STATUS_MAX_SIZE];
    uint32_t len = punderworks_audio_Status_encode(&m, buf);
    if (fNode->broadcast(PUNDERWORKS_AUDIO_STATUS_SIGNATURE, PUNDERWORKS_AUDIO_STATUS_ID, &fTid, kPriority, buf,
                         (uint16_t)len))
      fTimer.sent(*status, nowMs);
  }

private:
  static void onPlay(void *ctx, punder_can::Node &node, const CanardRxTransfer &t) {
    CanAudioServer &self = *static_cast<CanAudioServer *>(ctx);
    punderworks_audio_PlayRequest req;
    if (punderworks_audio_PlayRequest_decode(&t, &req)) return;  // malformed: no answer
    punderworks_audio_PlayResponse res;
    char ref[can_audio::kMaxName + 1];
    if (!can_audio::soundRef(req.name.data, req.name.len, ref)) {
      res.result = can_audio::kResultNotFound;
    } else {
      res.result = self.fPlay(self.fCtx, t.source_node_id, ref, (req.flags & can_audio::kFlagQueue) != 0,
                              req.token);
    }
    uint8_t buf[PUNDERWORKS_AUDIO_PLAY_RESPONSE_MAX_SIZE];
    uint32_t len = punderworks_audio_PlayResponse_encode(&res, buf);
    node.respond(t, PUNDERWORKS_AUDIO_PLAY_RESPONSE_SIGNATURE, buf, (uint16_t)len);
  }

  static void onControl(void *ctx, punder_can::Node &node, const CanardRxTransfer &t) {
    CanAudioServer &self = *static_cast<CanAudioServer *>(ctx);
    punderworks_audio_ControlRequest req;
    if (punderworks_audio_ControlRequest_decode(&t, &req)) return;
    punderworks_audio_ControlResponse res;
    res.ok = self.fControl(self.fCtx, t.source_node_id, req.op, req.value);
    uint8_t buf[PUNDERWORKS_AUDIO_CONTROL_RESPONSE_MAX_SIZE];
    uint32_t len = punderworks_audio_ControlResponse_encode(&res, buf);
    node.respond(t, PUNDERWORKS_AUDIO_CONTROL_RESPONSE_SIGNATURE, buf, (uint16_t)len);
  }

  punder_can::Node *fNode = nullptr;
  PlayFn fPlay = nullptr;
  ControlFn fControl = nullptr;
  void *fCtx = nullptr;
  can_audio::StatusTimer fTimer;
  uint8_t fTid = 0;
};

// The generated constants and can_audio.h's must agree.
static_assert(can_audio::kFlagQueue == PUNDERWORKS_AUDIO_PLAY_REQUEST_FLAG_QUEUE, "audio.Play flag");
static_assert(can_audio::kResultOk == PUNDERWORKS_AUDIO_PLAY_RESPONSE_RESULT_OK, "audio.Play result");
static_assert(can_audio::kResultNotFound == PUNDERWORKS_AUDIO_PLAY_RESPONSE_RESULT_NOT_FOUND, "audio.Play result");
static_assert(can_audio::kResultUnsupported == PUNDERWORKS_AUDIO_PLAY_RESPONSE_RESULT_UNSUPPORTED, "audio.Play result");
static_assert(can_audio::kResultQueueFull == PUNDERWORKS_AUDIO_PLAY_RESPONSE_RESULT_QUEUE_FULL, "audio.Play result");
static_assert(can_audio::kResultNoAudio == PUNDERWORKS_AUDIO_PLAY_RESPONSE_RESULT_NO_AUDIO, "audio.Play result");
static_assert(can_audio::kMaxName == sizeof(((punderworks_audio_PlayRequest *)0)->name.data), "audio.Play name");
static_assert(can_audio::kOpStop == PUNDERWORKS_AUDIO_CONTROL_REQUEST_OP_STOP, "audio.Control op");
static_assert(can_audio::kOpSetVolume == PUNDERWORKS_AUDIO_CONTROL_REQUEST_OP_SET_VOLUME, "audio.Control op");
static_assert(can_audio::kOpMute == PUNDERWORKS_AUDIO_CONTROL_REQUEST_OP_MUTE, "audio.Control op");
static_assert(can_audio::kOpUnmute == PUNDERWORKS_AUDIO_CONTROL_REQUEST_OP_UNMUTE, "audio.Control op");
static_assert(can_audio::kOpToggleMute == PUNDERWORKS_AUDIO_CONTROL_REQUEST_OP_TOGGLE_MUTE, "audio.Control op");
static_assert(NativeAudio::kCompleted == PUNDERWORKS_AUDIO_STATUS_REASON_COMPLETED, "audio.Status reason");
static_assert(NativeAudio::kStopped == PUNDERWORKS_AUDIO_STATUS_REASON_STOPPED, "audio.Status reason");
static_assert(NativeAudio::kInterrupted == PUNDERWORKS_AUDIO_STATUS_REASON_INTERRUPTED, "audio.Status reason");
static_assert(NativeAudio::kError == PUNDERWORKS_AUDIO_STATUS_REASON_ERROR, "audio.Status reason");

#endif
