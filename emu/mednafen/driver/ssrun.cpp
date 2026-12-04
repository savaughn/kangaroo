/*
 * ssrun: headless Mednafen Saturn. Boots a disc image through the BIOS for N
 * emulated seconds, with no window or audio, and writes PNG screenshots, a
 * per-second frame hash and the CD-block command log.
 *
 *   ssrun --cue game.cue --out DIR [--backend saroo|stock] [--seconds 30]
 *         [--shot 5,10,20] [--bios-jp F] [--bios-us F] [--fast]
 *         [--press 12.5:start[:0.2]]... [--cart auto|none|ram4] [-v]
 *
 * DIR gets shot_<t>.png, frames.txt (t, hash of the picture) and cdb.log.
 * The backend is chosen through the environment variables that
 * saroo/cdb_saroo.inc reads, set here before the Saturn module starts.
 */
#include <mednafen/mednafen.h>
#include <mednafen/mednafen-driver.h>
#include <mednafen/netplay-driver.h>
#include <mednafen/state-driver.h>
#include <mednafen/NativeVFS.h>
#include <mednafen/video/surface.h>
#include "../mednafen-1.32.1/src/ss/ss.h"
#include "../mednafen-1.32.1/src/ss/vdp2.h"

#include <zlib.h>
#include "../mednafen-1.32.1/src/ss/ss.h"
namespace MDFN_IEN_SS {
#include "../mednafen-1.32.1/src/ss/sh7095.h"
}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <string>
#include <vector>
#include <algorithm>

using namespace Mednafen;

static bool verbose;

void Mednafen::MDFND_OutputNotice(MDFN_NoticeType t, const char* s) noexcept
{
 fprintf(stderr, "%s%s\n", (t == MDFN_NOTICE_ERROR) ? "error: " : "", s);
}

void Mednafen::MDFND_OutputInfo(const char* s) noexcept
{
 if(verbose)
  fputs(s, stderr);
}

void Mednafen::MDFND_MidSync(EmulateSpecStruct*, const unsigned) { }
bool Mednafen::MDFND_CheckNeedExit(void) { return false; }
void Mednafen::MDFND_MediaSetNotification(uint32, uint32, uint32, uint32) { }
void Mednafen::MDFND_NetplayText(const char*, bool) { }
void Mednafen::MDFND_NetplaySetHints(bool, bool, uint32) { }
void Mednafen::MDFND_SetStateStatus(StateStatusStruct* status) noexcept { delete status; }
void Mednafen::MDFND_SetMovieStatus(StateStatusStruct* status) noexcept { delete status; }

/******************************************************************************/
/* PNG */

static void png_chunk(FILE* fp, const char* type, const uint8* data, uint32 len)
{
 uint8 hdr[8] = { (uint8)(len >> 24), (uint8)(len >> 16), (uint8)(len >> 8), (uint8)len,
		  (uint8)type[0], (uint8)type[1], (uint8)type[2], (uint8)type[3] };
 fwrite(hdr, 1, 8, fp);
 if(len)
  fwrite(data, 1, len, fp);
 uLong crc = crc32(0, hdr + 4, 4);
 if(len)
  crc = crc32(crc, data, len);
 uint8 c[4] = { (uint8)(crc >> 24), (uint8)(crc >> 16), (uint8)(crc >> 8), (uint8)crc };
 fwrite(c, 1, 4, fp);
}

static bool write_png(const char* path, const std::vector<uint8>& rgb, int w, int h)
{
 std::vector<uint8> raw;
 raw.reserve((size_t)(w * 3 + 1) * h);
 for(int y = 0; y < h; y++)
 {
  raw.push_back(0);
  raw.insert(raw.end(), rgb.begin() + (size_t)y * w * 3, rgb.begin() + (size_t)(y + 1) * w * 3);
 }
 uLongf zlen = compressBound(raw.size());
 std::vector<uint8> z(zlen);
 if(compress2(z.data(), &zlen, raw.data(), raw.size(), 6) != Z_OK)
  return false;

 FILE* fp = fopen(path, "wb");
 if(!fp)
  return false;
 static const uint8 sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
 fwrite(sig, 1, 8, fp);
 uint8 ihdr[13] = { (uint8)(w >> 24), (uint8)(w >> 16), (uint8)(w >> 8), (uint8)w,
		    (uint8)(h >> 24), (uint8)(h >> 16), (uint8)(h >> 8), (uint8)h, 8, 2, 0, 0, 0 };
 png_chunk(fp, "IHDR", ihdr, 13);
 png_chunk(fp, "IDAT", z.data(), zlen);
 png_chunk(fp, "IEND", nullptr, 0);
 fclose(fp);
 return true;
}

/* The visible picture as packed RGB. Lines can differ in width (hi-res
   lines); each is stretched to the widest one. */
static void grab(const MDFN_Surface* s, const EmulateSpecStruct& es, std::vector<uint8>& rgb, int& w, int& h)
{
 const MDFN_Rect& r = es.DisplayRect;
 h = r.h;
 w = 0;
 for(int y = 0; y < h; y++)
  w = std::max<int>(w, es.LineWidths[r.y + y]);
 if(w <= 0)
  w = r.w;
 rgb.assign((size_t)w * h * 3, 0);

 const MDFN_PixelFormat& pf = s->format;
 for(int y = 0; y < h; y++)
 {
  const uint32* line = s->pixels + (size_t)(r.y + y) * s->pitchinpix + r.x;
  const int lw = std::max<int>(1, es.LineWidths[r.y + y]);
  for(int x = 0; x < w; x++)
  {
   const uint32 p = line[(int64)x * lw / w];
   uint8* o = &rgb[((size_t)y * w + x) * 3];
   o[0] = p >> pf.Rshift;
   o[1] = p >> pf.Gshift;
   o[2] = p >> pf.Bshift;
  }
 }
}

/******************************************************************************/

static const char* const pad_buttons[16] =
{
 "z", "y", "x", "rs", "up", "down", "left", "right", "b", "c", "a", "start", "", "", "", "ls"
};

struct Press
{
 double t, dur;
 unsigned bit;
};

static void usage(void)
{
 fprintf(stderr,
	"usage: ssrun --cue game.cue --out DIR [--backend saroo|stock] [--seconds N]\n"
	"             [--shot t1,t2,...] [--shot-every S [--shot-from T]] [--bios-jp F] [--bios-us F] [--region R] [--cart-rom F] [--fast]\n"
	"             [--press t:button[:dur]]... [--cart auto|none|ram4] [--latency-ns N]\n"
	"             [--pack game.lang] [--fwlog N] [--busy-us N] [--mednafen-timing]\n"
	"             [--load ADDR:FILE[@T]]... [--dump ADDR:LEN:FILE]... [--swap T[:DISC]]... [-v]\n");
 exit(2);
}

int main(int argc, char** argv)
{
 std::string cue, out, pack, backend = "saroo", cart = "auto";
 // Default BIOS images: ~/Documents/bios/. --bios-jp and --bios-us override them.
 const char* home = getenv("HOME");
 const std::string bios_dir = std::string(home ? home : ".") + "/Documents/bios/";
 std::string bios_jp = bios_dir + "sega_101.bin";
 std::string bios_us = bios_dir + "mpr-17933.bin";
 std::string cart_rom;	// ROM for --cart ar4mp, e.g. firmware/saturn/test/cdboot_test.bin
 std::string region;	// ss.region (jp, na, eu, kr, tw, as, br, la); empty: from the disc
 double seconds = 30, shot_every = 0, shot_from = 0;
 std::vector<double> shots;
 std::vector<Press> presses;
 bool fast = false, dump_vdp2 = false;
 struct Dump { uint32 addr, len; std::string file; };
 std::vector<Dump> dumps;
 struct Load { uint32 addr; std::string file; double t; bool done; };
 std::vector<Load> loads;
 // --swap T[:DISC]: open the tray at T and close it 1 s later on disc DISC of an
 // .m3u --cue (default: the next one). Mednafen's stock CD block sees a lid open.
 struct Swap { double t; int disc; int stage; };
 std::vector<Swap> swaps;
 const char* latency = nullptr;
 const char* fwlog = nullptr;
 const char* busy_us = nullptr;
 // --state-in F: restore a Mednafen save state before the first frame (times then
 // count from 0); --state-out F: save one after the last frame. Stock backend.
 std::string state_in, state_out;

 for(int i = 1; i < argc; i++)
 {
  std::string a = argv[i];
  auto next = [&]() -> std::string { if(i + 1 >= argc) usage(); return argv[++i]; };

  if(a == "--cue") cue = next();
  else if(a == "--pack") pack = next();
  else if(a == "--out") out = next();
  else if(a == "--backend") backend = next();
  else if(a == "--seconds") seconds = atof(next().c_str());
  else if(a == "--shot-from") shot_from = atof(next().c_str());
  else if(a == "--shot")
  {
   std::string l = next();
   for(size_t p = 0; p < l.size();)
   {
    size_t c = l.find(',', p);
    if(c == std::string::npos) c = l.size();
    shots.push_back(atof(l.substr(p, c - p).c_str()));
    p = c + 1;
   }
  }
  else if(a == "--shot-every") shot_every = atof(next().c_str());
  else if(a == "--bios-jp") bios_jp = next();
  else if(a == "--bios-us") bios_us = next();
  else if(a == "--region") region = next();
  else if(a == "--cart-rom") cart_rom = next();
  else if(a == "--fast") fast = true;
  else if(a == "--state-in") state_in = next();
  else if(a == "--state-out") state_out = next();
  else if(a == "--cart") cart = next();
  else if(a == "--vdp2") dump_vdp2 = true;
  else if(a == "--latency-ns") latency = argv[++i];
  else if(a == "--fwlog") fwlog = argv[++i];
  else if(a == "--busy-us") busy_us = argv[++i];
  else if(a == "--mednafen-timing") setenv("MDFN_SS_CDB_SEEK", "mednafen", 1);
  else if(a == "--press")
  {
   std::string p = next();
   Press pr = { 0, 0.15, 0 };
   size_t c1 = p.find(':');
   if(c1 == std::string::npos) usage();
   pr.t = atof(p.substr(0, c1).c_str());
   size_t c2 = p.find(':', c1 + 1);
   std::string b = p.substr(c1 + 1, (c2 == std::string::npos) ? std::string::npos : c2 - c1 - 1);
   if(c2 != std::string::npos) pr.dur = atof(p.substr(c2 + 1).c_str());
   pr.bit = 99;
   for(unsigned k = 0; k < 16; k++)
    if(b == pad_buttons[k] && *pad_buttons[k])
     pr.bit = k;
   if(pr.bit == 99) { fprintf(stderr, "unknown button %s\n", b.c_str()); return 2; }
   presses.push_back(pr);
  }
  else if(a == "--load")
  {
   // A file into work RAM at emulated time T (default 0). The BIOS clears work RAM while it
   // starts, so a test that needs data there loads it after that (about 5 s) and before it runs.
   std::string d = next();
   size_t c1 = d.find(':'), at = d.rfind('@');
   if(c1 == std::string::npos) usage();
   double lt = (at != std::string::npos && at > c1) ? atof(d.c_str() + at + 1) : 0;
   loads.push_back({(uint32)strtoul(d.c_str(), nullptr, 0), d.substr(c1 + 1, (at != std::string::npos && at > c1) ? at - c1 - 1 : std::string::npos), lt, false});
  }
  else if(a == "--dump")
  {
   // Saturn memory at the end of the run: work RAM, and the SAROO window at 0x02800000 (backend saroo).
   std::string d = next();
   size_t c1 = d.find(':'), c2 = d.find(':', c1 + 1);
   if(c1 == std::string::npos || c2 == std::string::npos) usage();
   dumps.push_back({(uint32)strtoul(d.c_str(), nullptr, 0), (uint32)strtoul(d.c_str() + c1 + 1, nullptr, 0), d.substr(c2 + 1)});
  }
  else if(a == "--swap")
  {
   std::string d = next();
   size_t c = d.find(':');
   swaps.push_back({atof(d.c_str()), (c == std::string::npos) ? -1 : atoi(d.c_str() + c + 1), 0});
  }
  else if(a == "-v") verbose = true;
  else usage();
 }
 if(cue.empty() || out.empty() || (backend != "saroo" && backend != "stock"))
  usage();
 if(shot_every > 0)
  for(double t = shot_from + shot_every; t <= seconds + 1e-9; t += shot_every)
   shots.push_back(t);
 std::sort(shots.begin(), shots.end());

 mkdir(out.c_str(), 0755);
 std::string base = out + "/.mednafen";
 mkdir(base.c_str(), 0755);

 char absbuf[PATH_MAX];
 std::string cue_abs = realpath(cue.c_str(), absbuf) ? absbuf : cue;
 std::string log = out + "/cdb.log";

 setenv("MDFN_SS_CDB", backend.c_str(), 1);
 setenv("MDFN_SS_CDB_IMAGE", cue_abs.c_str(), 1);
 if(!pack.empty()) setenv("MDFN_SS_CDB_PACK", pack.c_str(), 1);
 setenv("MDFN_SS_CDB_LOG", log.c_str(), 1);
 setenv("MDFN_SS_CDB_FAST", fast ? "1" : "0", 1);
 if(latency) setenv("MDFN_SS_CDB_LATENCY_NS", latency, 1);
 if(fwlog) setenv("MDFN_SS_CDB_FWLOG", fwlog, 1);
 if(busy_us) setenv("MDFN_SS_CDB_BUSY_US", busy_us, 1);
 // The console's SMPC area code, which the menu hands the MCU with MC_AREA.
 static const struct { const char* name; const char* code; } areas[] =
  { {"jp","1"}, {"tw","2"}, {"na","4"}, {"br","5"}, {"kr","6"}, {"as","10"}, {"eu","12"}, {"la","13"} };
 for(auto const& ar : areas)
  if(region == ar.name)
   setenv("MDFN_SS_CDB_AREA", ar.code, 0);	// an AREA already set wins (0: no MC_AREA)

 if(!MDFNI_Init())
  return 1;
 if(!MDFNI_InitFinalize(base.c_str()))
  return 1;

 MDFNI_SetSetting("ss.bios_jp", bios_jp);
 MDFNI_SetSetting("ss.bios_na_eu", bios_us);
 MDFNI_SetSetting("ss.bios_sanity", "0");
 MDFNI_SetSetting("ss.cd_sanity", "0");
 MDFNI_SetSetting("ss.region_autodetect", region.empty() ? "1" : "0");
 if(!region.empty())
  MDFNI_SetSetting("ss.region_default", region);
 MDFNI_SetSetting("ss.cart", cart);
 if(!cart_rom.empty())
 {
  char rb[PATH_MAX];
  MDFNI_SetSetting("ss.cart.satar4mp_path", realpath(cart_rom.c_str(), rb) ? rb : cart_rom.c_str());
 }
 MDFNI_SetSetting("ss.cart.auto_default", "backup");
 MDFNI_SetSetting("cd.image_memcache", "0");
 MDFNI_SetSetting("filesys.untrusted_fip_check", "0");
 MDFNI_SetSetting("cheats", "0");

 MDFNGI* gi = MDFNI_LoadGame("ss", &NVFS, cue_abs.c_str());
 if(!gi)
 {
  fprintf(stderr, "can't load %s\n", cue_abs.c_str());
  return 1;
 }

 // The drive starts with its tray open; the frontend closes it (state 2,
 // "Tray Closed", disc 0).
 MDFNI_SetMedia(0, 2, 0, 0);

 // Port 1 gets a gamepad; the others their first device ("none", or the
 // built-in reset/power buttons). Every port needs a buffer.
 uint8* pad = nullptr;
 for(unsigned port = 0; port < gi->PortInfo.size(); port++)
 {
  unsigned dev = 0;
  for(unsigned d = 0; d < gi->PortInfo[port].DeviceInfo.size(); d++)
   if(port == 0 && !strcmp(gi->PortInfo[port].DeviceInfo[d].ShortName, "gamepad"))
    dev = d;
  uint8* p = MDFNI_SetInput(port, dev);
  if(port == 0)
   pad = p;
 }

 MDFN_PixelFormat pf(MDFN_COLORSPACE_RGB, 4, 0, 8, 16, 24);
 MDFN_Surface surf(nullptr, gi->fb_width, gi->fb_height, gi->fb_width, pf);
 std::vector<int32> lw(gi->fb_height, 0);
 std::vector<int16> sound(48000 * 2);

 FILE* frames = fopen((out + "/frames.txt").c_str(), "w");
 fprintf(frames, "# t_s  frame  width x height  crc32 of the picture\n");

 const double clock = (double)gi->MasterClock / MDFN_MASTERCLOCK_FIXED(1);
 int64 cycles = 0;
 size_t next_shot = 0;
 double next_hash = 0;
 uint32 last_crc = 0;
 int frame = 0;

 if(!state_in.empty())
 {
  char rb[PATH_MAX];
  if(!MDFNI_LoadState(realpath(state_in.c_str(), rb) ? rb : state_in.c_str(), nullptr))
  { fprintf(stderr, "can't load state %s\n", state_in.c_str()); return 1; }
  fprintf(stderr, "ssrun: state loaded from %s\n", state_in.c_str());
 }

 while((double)cycles / clock < seconds)
 {
  const double t = (double)cycles / clock;

  if(pad)
  {
   uint16 bits = 0;
   for(auto& p : presses)
    if(t >= p.t && t < p.t + p.dur)
     bits |= 1 << p.bit;
   pad[0] = bits;
   pad[1] = bits >> 8;
  }

  for(auto& l : loads)
   if(!l.done && t >= l.t)
   {
    FILE* lf = fopen(l.file.c_str(), "rb");
    if(!lf) { fprintf(stderr, "can't read %s\n", l.file.c_str()); return 1; }
    int c;
    for(uint32 a = l.addr; (c = fgetc(lf)) != EOF; a++)
     gi->CheatInfo.MemWrite(a, c);
    fclose(lf);
    l.done = true;
   }

  for(auto& sw : swaps)
  {
   static int cur_disc = 0;
   if(sw.stage == 0 && t >= sw.t)
   {
    MDFNI_SetMedia(0, 0, cur_disc, 0);	// Tray Open
    fprintf(stderr, "ssrun: %.2f s tray open\n", t);
    sw.stage = 1;
   }
   else if(sw.stage == 1 && t >= sw.t + 1.0)
   {
    cur_disc = (sw.disc >= 0) ? sw.disc : cur_disc + 1;
    MDFNI_SetMedia(0, 2, cur_disc, 0);	// Tray Closed, disc cur_disc
    fprintf(stderr, "ssrun: %.2f s tray closed on disc %d\n", t, cur_disc);
    sw.stage = 2;
   }
  }

  EmulateSpecStruct es;
  es.surface = &surf;
  es.LineWidths = lw.data();
  es.SoundRate = 44100;
  es.SoundBuf = sound.data();
  es.SoundBufMaxSize = sound.size() / 2;
  es.SoundVolume = 1.0;
  es.soundmultiplier = 1.0;
  MDFNI_Emulate(&es);
  cycles += es.MasterCycles;
  frame++;
  /* SSRUN_PC=file: master and slave SH-2 PC and PR at the end of each frame, to find
     where a game is stuck. */
  static FILE* pcf = getenv("SSRUN_PC")? fopen(getenv("SSRUN_PC"), "w") : NULL;
  if(pcf)
   fprintf(pcf, "%.3f %08x %08x  slave %08x %08x\n", (double)cycles / clock, MDFN_IEN_SS::CPU[0].PC, MDFN_IEN_SS::CPU[0].PR, MDFN_IEN_SS::CPU[1].PC, MDFN_IEN_SS::CPU[1].PR);

  const double tn = (double)cycles / clock;
  const bool want_shot = next_shot < shots.size() && tn >= shots[next_shot];
  const bool want_hash = tn >= next_hash;

  if(want_shot || want_hash)
  {
   std::vector<uint8> rgb;
   int w, h;
   grab(&surf, es, rgb, w, h);
   const uint32 crc = crc32(0, rgb.data(), rgb.size());

   if(want_hash)
   {
    fprintf(frames, "%7.2f %6d  %3dx%-3d  %08x%s\n", tn, frame, w, h, crc, (crc == last_crc) ? "  same" : "");
    fflush(frames);
    last_crc = crc;
    next_hash += 1.0;
   }
   while(next_shot < shots.size() && tn >= shots[next_shot])
   {
    char name[64];
    snprintf(name, sizeof(name), "/shot_%05.1f.png", shots[next_shot]);
    write_png((out + name).c_str(), rgb, w, h);
    next_shot++;
   }
  }
 }

 if(dump_vdp2)
 {
  using namespace MDFN_IEN_SS::VDP2;
  fprintf(stderr, "vdp2: RAMCTL=%04x BGON=%04x CHCTLA=%04x PRINA=%04x CYCB1=%08x\n",
          GetRegister(GSREG_RAMCTL, nullptr, 0), GetRegister(GSREG_BGON, nullptr, 0),
          GetRegister(GSREG_CHCTLA, nullptr, 0), GetRegister(GSREG_PRINA, nullptr, 0),
          GetRegister(GSREG_CYCB1, nullptr, 0));
 }
 fclose(frames);
 for(auto& d : dumps)
 {
  FILE* df = fopen(d.file.c_str(), "wb");
  if(!df) { fprintf(stderr, "can't write %s\n", d.file.c_str()); continue; }
  for(uint32 i = 0; i < d.len; i++)
   fputc(gi->CheatInfo.MemRead(d.addr + i), df);
  fclose(df);
 }
 if(!state_out.empty())
 {
  if(!MDFNI_SaveState(state_out.c_str(), nullptr, nullptr, nullptr, nullptr))
   fprintf(stderr, "can't save state %s\n", state_out.c_str());
  else
   fprintf(stderr, "ssrun: state saved to %s\n", state_out.c_str());
 }
 MDFNI_CloseGame();
 MDFNI_Kill();
 fprintf(stderr, "ssrun: %d frames, %.2f s emulated, output in %s\n", frame, (double)cycles / clock, out.c_str());
 return 0;
}
