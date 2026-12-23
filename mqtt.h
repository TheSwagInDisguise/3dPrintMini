// Tiny MQTT 3.1.1 client. Status reports are parsed straight off the socket,
// so a 20 KB report never has to fit in the ESP8266's memory.
#pragma once
#include <Arduino.h>
#include <Client.h>
#include "state.h"

class BambuMqtt {
 public:
  explicit BambuMqtt(Client &c) : net(c) {}
  // Socket must already be open. Returns 0 on success, or an MQTT refusal code
  // (4/5 = wrong access code), or -1 for no/garbled reply.
  int begin(const char *user, const char *pass, const char *serial);
  bool loop(PrinterState &st);   // false = connection lost
  void requestAll();
  int product = 0;               // model the printer says it is (0 = not told yet)
  uint32_t lastReport = 0;
  uint32_t reports = 0;

 private:
  Client &net;
  char serialNo[24] = "";
  uint32_t lastPing = 0, lastRx = 0;
  uint8_t rx[256];            // reading in blocks is far faster than byte by byte over TLS
  uint16_t rxPos = 0, rxLen = 0;
  bool ready() { return rxPos < rxLen || net.available() > 0; }
  int readByte();
  bool readHeader(uint8_t &type, uint32_t &len);
  void ask(const char *json);
  bool skip(uint32_t n);
  bool send(uint8_t type, const uint8_t *body, size_t len);
  bool parseReport(uint32_t len, PrinterState &st);
};
