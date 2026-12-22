#include <cstdio>
#include <cstring>
#include <circle/memio.h>
#include "hdmi_aspect.h"
static u32 cfg, mem[0x400];                // packet RAM words at +0x400
static int writes_while_on = 0;
u32 read32(uintptr a) {
  if (a == 0x3F9020A0) return cfg;
  if (a == 0x3F9020A4) return cfg & 0xFFFF;           // status follows the enable bits
  return mem[(a - 0x3F902400) / 4];
}
void write32(uintptr a, u32 v) {
  if (a == 0x3F9020A0) { cfg = v; return; }
  if (cfg & (1u << 2)) writes_while_on++;             // must stop the packet before rewriting it
  mem[(a - 0x3F902400) / 4] = v;
}
static void load(const unsigned char *b, int n) {     // store like the vc4 driver does
  memset(mem, 0, sizeof mem); unsigned char buf[0x24] = {0}; memcpy(buf, b, n);
  for (int i = 0, w = 0; i < n; i += 7) {
    mem[0x24/4*2 + w++] = buf[i] | buf[i+1] << 8 | buf[i+2] << 16;
    mem[0x24/4*2 + w++] = buf[i+3] | buf[i+4] << 8 | buf[i+5] << 16 | (u32) buf[i+6] << 24;
  }
}
static unsigned char getb(int i) { u32 w; int g = i / 7, r = i % 7; if (r < 3) { w = mem[0x24/4*2 + g*2]; return (w >> (8*r)) & 0xFF; } w = mem[0x24/4*2 + g*2 + 1]; return (w >> (8*(r-3))) & 0xFF; }
static bool valid() { unsigned s = 0; for (int i = 0; i < 17; i++) s += getb(i); return (s & 0xFF) == 0; }
int main() {
  unsigned char avi[17] = { 0x82, 2, 13, 0, 0x00, 0x10, 0x00, 0x01, 0,0,0,0,0,0,0,0,0 };   // RGB, M=4:3, VIC 1
  unsigned s = 0; for (int i = 0; i < 17; i++) s += avi[i]; avi[3] = 0x100 - (s & 0xFF);
  int bad = 0;
  cfg = (1u << 16) | (1u << 2); load(avi, 17);
  int r = HdmiAspectApply(1);
  printf("to 16:9: r=%d M1M0=%u VIC=%u checksum_ok=%d\n", r, (getb(5) >> 4) & 3, getb(7), valid());
  if (r != 1 || ((getb(5) >> 4) & 3) != 2 || getb(7) != 1 || !valid() || writes_while_on) bad++;
  r = HdmiAspectApply(0);
  printf("to 4:3 : r=%d M1M0=%u VIC=%u checksum_ok=%d\n", r, (getb(5) >> 4) & 3, getb(7), valid());
  if (r != 1 || ((getb(5) >> 4) & 3) != 1 || !valid()) bad++;
  // other PB2 bits (colorimetry, active format) and other bytes are preserved
  avi[5] = 0xC8; avi[8] = 0x55; avi[3] = 0; s = 0; for (int i = 0; i < 17; i++) s += avi[i]; avi[3] = 0x100 - (s & 0xFF); load(avi, 17);
  HdmiAspectApply(1); printf("PB2=%02X PB5=%02X (want E8 55)\n", getb(5), getb(8)); if (getb(5) != 0xE8 || getb(8) != 0x55 || !valid()) bad++;
  // VIC wrong (e.g. 4) gets forced to 1
  avi[7] = 4; avi[3] = 0; s = 0; for (int i = 0; i < 17; i++) s += avi[i]; avi[3] = 0x100 - (s & 0xFF); load(avi, 17);
  HdmiAspectApply(0); if (getb(7) != 1 || !valid()) { printf("VIC not forced\n"); bad++; }
  // refuse: DVI (packet RAM off), AVI bit off, bad checksum, wrong type
  cfg = 0; load(avi, 17); if (HdmiAspectApply(1) != 0) bad++;
  cfg = 1u << 16; if (HdmiAspectApply(1) != 0) bad++;
  cfg = (1u << 16) | (1u << 2); avi[3] ^= 1; load(avi, 17); u32 w1 = mem[0x24/4*2+1]; if (HdmiAspectApply(1) != 0 || mem[0x24/4*2+1] != w1) { printf("touched bad packet\n"); bad++; }
  printf(bad ? "FAIL\n" : "PASS: AVI InfoFrame patch\n"); return bad;
}
