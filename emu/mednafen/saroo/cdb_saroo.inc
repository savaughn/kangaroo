/******************************************************************************/
/* SAROO: the cart's CD block (firmware/mcu, built for the host) in place of
   Mednafen's, plus a command log for both, in the firmware's format.

   Included at the end of src/ss/cdb.cpp. Selected by environment variables,
   so the stock build and settings are untouched:

     MDFN_SS_CDB=saroo           use the SAROO firmware (default: stock)
     MDFN_SS_CDB_IMAGE=x.cue     the image the firmware mounts (saroo only)
     MDFN_SS_CDB_FAST=1          firmware "fast" timing
     MDFN_SS_CDB_LATENCY_NS=n    FPGA IRQ -> MCU handler (default 2000)
     MDFN_SS_CDB_FWLOG=n         firmware LOG() level (default 1)
     MDFN_SS_CDB_LOG=path        write the command log here at exit (both)
*/
/******************************************************************************/

extern "C" {
#include "host.h"
}

static bool Saroo_Active;
static bool CmdLog_Inited;
static uint64 CDB_ClockAcc;       // CDB clocks (11.2896 MHz), 32.32 fixed point

static uint64 CDB_TimeNS(void)
{
 return (uint64)(((unsigned __int128)CDB_ClockAcc * 1000000000u) / ((unsigned __int128)11289600 << 32));
}

static void CDB_AddClocks(int64 clocks)
{
 CDB_ClockAcc += clocks;
}

static const char* CDB_Env(const char* name)
{
 const char* v = getenv(name);
 return (v && *v) ? v : NULL;
}

/******************************************************************************/
/* Stock CDB command log, written like the firmware's cdb_log_save(). */

static struct
{
 uint16 cr[4], resp[4];
 uint16 raised, hirq_before;
 uint32 repeats;
 uint32 ms;
 bool done;
} *CmdLog;
static uint32 CmdLog_N, CmdLog_Max;
static int32 CmdLog_Cur = -1;

static void CmdLog_Begin(const uint16* cd, uint16 hirq)
{
 if(!CmdLog)
 {
  CmdLog_Max = 1 << 20;
  CmdLog = (decltype(CmdLog))calloc(CmdLog_Max, sizeof(*CmdLog));
 }

 if(CmdLog_N > 0)
 {
  auto& e = CmdLog[CmdLog_N - 1];
  if((cd[0] >> 8) == 0 && (e.cr[0] >> 8) == 0 && e.done)
  {
   e.repeats++;
   e.done = false;
   CmdLog_Cur = CmdLog_N - 1;
   return;
  }
 }

 if(CmdLog_N >= CmdLog_Max)
  return;

 auto& e = CmdLog[CmdLog_N];
 memcpy(e.cr, cd, sizeof(e.cr));
 memset(e.resp, 0, sizeof(e.resp));
 e.raised = 0;
 e.hirq_before = hirq;
 e.repeats = 1;
 e.ms = CDB_TimeNS() / 1000000;
 e.done = false;
 CmdLog_Cur = CmdLog_N;
 CmdLog_N++;
}

static void CmdLog_Raise(uint16 bits)
{
 if(CmdLog_Cur >= 0)
  CmdLog[CmdLog_Cur].raised |= bits & ~HIRQ_CMOK;
}

static void CmdLog_End(const uint16* res)
{
 if(CmdLog_Cur < 0)
  return;

 auto& e = CmdLog[CmdLog_Cur];
 memcpy(e.resp, res, sizeof(e.resp));
 e.done = true;
 CmdLog_Cur = -1;
}

static void CmdLog_Save(const char* path)
{
 FILE* fp = fopen(path, "wb");

 if(!fp)
  return;

 fprintf(fp, "# %u entries. n  time_s  CR1 CR2 CR3 CR4 > RESP1-4  raised  HIRQ-before  repeats\r\n", CmdLog_N);
 for(uint32 i = 0; i < CmdLog_N; i++)
 {
  auto& e = CmdLog[i];
  if(e.done)
   fprintf(fp, "%5u %4u.%03u  %04x %04x %04x %04x > %04x %04x %04x %04x  %04x  %04x x%u\r\n", i, e.ms / 1000, e.ms % 1000,
	e.cr[0], e.cr[1], e.cr[2], e.cr[3], e.resp[0], e.resp[1], e.resp[2], e.resp[3], e.raised, e.hirq_before, e.repeats);
  else
   fprintf(fp, "%5u %4u.%03u  %04x %04x %04x %04x > ... (never finished)  %04x x%u\r\n", i, e.ms / 1000, e.ms % 1000,
	e.cr[0], e.cr[1], e.cr[2], e.cr[3], e.hirq_before, e.repeats);
 }
 fclose(fp);
}

/******************************************************************************/
/* SAROO backend */

static void Saroo_SetIRQ(int level)
{
 SCU_SetInt(16, (bool)level);
}

static void Saroo_Console(const char* s)
{
 fprintf(stderr, "[mcu %8.3f] %s", (double)CDB_TimeNS() / 1e9, s);
}

static bool Saroo_Init(void)
{
 const char* sel = CDB_Env("MDFN_SS_CDB");

 if(!sel || strcmp(sel, "saroo"))
  return false;

 const char* image = CDB_Env("MDFN_SS_CDB_IMAGE");
 if(!image)
 {
  fprintf(stderr, "[saroo] MDFN_SS_CDB_IMAGE is not set\n");
  abort();
 }

 static std::string image_s;
 image_s = image;

 SarooConfig c;
 memset(&c, 0, sizeof(c));
 c.image = image_s.c_str();
 c.fast = CDB_Env("MDFN_SS_CDB_FAST") ? atoi(CDB_Env("MDFN_SS_CDB_FAST")) : 0;
 c.pack = CDB_Env("MDFN_SS_CDB_PACK");
 c.exti_latency_ns = CDB_Env("MDFN_SS_CDB_LATENCY_NS") ? atoi(CDB_Env("MDFN_SS_CDB_LATENCY_NS")) : 2000;
 c.log_level = CDB_Env("MDFN_SS_CDB_FWLOG") ? atoi(CDB_Env("MDFN_SS_CDB_FWLOG")) : 1;
 c.set_irq = Saroo_SetIRQ;
 c.console = Saroo_Console;

 saroo_init(&c);
 fprintf(stderr, "[saroo] CD block: SAROO firmware, image %s (%s timing)\n", image, c.fast ? "fast" : "real");
 return true;
}

static sscpu_timestamp_t Saroo_Update(sscpu_timestamp_t timestamp)
{
 if(timestamp >= lastts)
 {
  CDB_AddClocks((int64)(timestamp - lastts) * CDB_ClockRatio);
  lastts = timestamp;
 }

 const uint64 now = CDB_TimeNS();
 saroo_advance(now);

 uint64 next = saroo_next_event();
 const uint64 cap = now + 1000000;	// at least every 1 ms

 if(next > cap)
  next = cap;
 if(next <= now)
  next = now + 1;

 // ns -> CDB clocks (32.32) -> CPU cycles
 const unsigned __int128 dclk = ((unsigned __int128)(next - now) * ((uint64)11289600 << 32) + 999999999) / 1000000000u;
 const uint64 cycles = (uint64)((dclk + CDB_ClockRatio - 1) / CDB_ClockRatio);

 return timestamp + (sscpu_timestamp_t)std::max<uint64>(1, cycles);
}

static void Saroo_Sync(void)
{
 sscpu_timestamp_t nt = Saroo_Update(SH7095_mem_timestamp);
 SS_SetEventNT(&events[SS_EVENT_CDB], nt);
}

static uint16 Saroo_Read(uint32 offset)
{
 Saroo_Sync();
 uint16 r = saroo_read(offset);
 SS_SetEventNT(&events[SS_EVENT_CDB], Saroo_Update(SH7095_mem_timestamp));
 return r;
}

static void Saroo_Write(uint32 offset, uint16 DB, uint16 mask)
{
 Saroo_Sync();
 saroo_write(offset, DB, mask);
 SS_SetEventNT(&events[SS_EVENT_CDB], Saroo_Update(SH7095_mem_timestamp));
}

/******************************************************************************/

static void CDB_LogInit(void)
{
 if(CmdLog_Inited)
  return;
 CmdLog_Inited = true;
 Saroo_Active = Saroo_Init();
}

static void CDB_LogSave(void)
{
 const char* path = CDB_Env("MDFN_SS_CDB_LOG");

 if(!path)
  return;

 if(Saroo_Active)
  saroo_save_log(path);
 else
  CmdLog_Save(path);
 fprintf(stderr, "[cdb] command log: %s\n", path);
}
