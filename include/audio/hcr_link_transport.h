// hcr_link_transport.h
// Adapter between HumanCyborgRelationsAPI's HCRTransport hook (hcr.h) and the
// framing/routing rules in hcr_link.h. Installed on HCRVocalizer whenever HCR
// is the audio hardware; it re-reads params on every command, so changing
// hcrlink, hcrbridge or outboundserial applies live with no reboot. It also
// opens the HCR's serial port when a link needs it (HcrPortOpener).
#pragma once

#include <hcr.h>

#include "audio/hcr_link.h"
#include "config/params.h"

class HcrLinkTransport : public HCRTransport {
public:
  HcrLinkTransport(const AmidalaParameters &params, HcrLinkSink &sink)
      : fParams(params), fSink(sink) {}

  // What opens the HCR's serial port (HCRVocalizer::begin(0)).
  void setOpener(void (*open)(void *ctx), void *ctx) { fOpener.set(open, ctx); }
  void openIfWired() { fOpener.openFor(fParams.hcrlink); }

  bool send(const char *command) override {
    openIfWired();
    return hcrLinkRoute(fParams.hcrlink, fParams.outboundserial == 1, command, fSink);
  }

private:
  const AmidalaParameters &fParams;
  HcrLinkSink &fSink;
  HcrPortOpener fOpener;
};
