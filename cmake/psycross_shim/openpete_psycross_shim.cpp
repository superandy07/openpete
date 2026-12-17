/* openpete_psycross_shim.cpp - definitions for openpete_psycross_ext.h and
 * the stand-in PsyX_SPUFeed.h.
 *
 * Stage 1 of building openpete on the public PsyCross: everything links.
 * Most of these are placeholders: they do nothing and answer "nothing
 * there", which openpete's callers already handle (a savestate without SPU
 * state, a capture that is not active, no present FBO to read back). The
 * comment on each group says what stays missing until it is written for
 * real; PsyX_Sys_HandleEvent is real and lives in the PsyX_main.cpp overlay.
 */
#include "PsyX/PsyX_public.h"
#include "PsyX/PsyX_render.h"   /* GR_ReadVRAM, GR_CopyVRAM */
#include "openpete_psycross_ext.h"
#include "../feed_root/third_party/PsyCross/src/audio/PsyX_SPUFeed.h"

#include "psx/libgpu.h"
#include "psx/libspu.h"            /* SpuCommonAttr, for the XA log */            /* the shim's overlay: DRAWENV without `drt` */

#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* openpete's thunks read and write the game's own DRAWENV and DISPENV in
 * guest RAM through PsyCross's structs, so the shared fields must sit where
 * the PlayStation's libgpu puts them. */
static_assert(offsetof(DRAWENV, tpage) == 0x14, "DRAWENV.tpage must be at 0x14");
static_assert(offsetof(DRAWENV, dtd)   == 0x16, "DRAWENV.dtd must be at 0x16");
static_assert(offsetof(DRAWENV, dfe)   == 0x17, "DRAWENV.dfe must be at 0x17");
static_assert(offsetof(DRAWENV, isbg)  == 0x18, "DRAWENV.isbg must be at 0x18");
static_assert(offsetof(DRAWENV, r0)    == 0x19, "DRAWENV.r0 must be at 0x19");
static_assert(offsetof(DRAWENV, b0)    == 0x1B, "DRAWENV.b0 must be at 0x1B");
static_assert(offsetof(DISPENV, isinter) == 0x10, "DISPENV.isinter must be at 0x10");
static_assert(sizeof(DISPENV) == 0x14, "DISPENV must be 0x14 bytes");

extern "C" {

/* ---- system ----------------------------------------------------------- */

int   g_psyx_null_gpu = 0;              /* TODO stage 2: honour it in PsyX_Initialise */
int   g_psyx_present_native_raster = 0;
float g_psyx_render_aspect_factor = 1.0f;

/* TODO stage 2: the public raster always dithers what asks for it. */
void PsyX_SetDithering(int enable) { (void)enable; }

/* ---- pad ---------------------------------------------------------------
 * openpete decodes player 1 itself and stamps the result into the override
 * channel below; the PsyX_pad.cpp overlay writes it into the game's pad
 * buffer, and defines the decode (PsyX_Pad_DecodeP1, _DecodeGamepad) and the
 * readbacks (PsyX_Pad_GetLastP1Bits, _GetLastP1Analog, _P1Ready).
 * PsyX_Pad_GetGamepad stays empty: PsyCross keeps rumbling the pads itself,
 * and openpete's own rumble driver stays off so the two never fight. */

unsigned short g_PsyX_Pad_InputOverride = 0xFFFF;
unsigned char  g_PsyX_Pad_AnalogOverride[4] = { 128, 128, 128, 128 };
int            g_PsyX_Pad_OverrideActive = 0;
unsigned char (*g_PsyX_Pad_StickMap)(int value) = nullptr;
void (*g_PsyX_Pad_ActuatorRegister)(int slot, unsigned char* table, int len) = nullptr;

void*          PsyX_Pad_GetGamepad(int slot) { (void)slot; return nullptr; }

/* ---- CD ----------------------------------------------------------------
 * PsyX_CDFS_SetMemRead / SetReadObserver are real, in the libcd.c overlay
 * (cmake/psycross_shim/third_party/PsyCross/src/psx/libcd.c). */

int g_cdXaStartLBA = 0;
int g_cdXaStartVBL = 0;

/* The CD command queue and its savestate hooks are in the libcd.c overlay. */

/* ---- XA ----------------------------------------------------------------
 * Real: XA-ADPCM streaming (the games' music and cutscene speech). The thunks
 * start a stream at the CdlReadS LBA with the CdlSetfilter file and channel,
 * then pump it to the drive head's LBA each VBL body. Each sector the head
 * passes is read raw from the image (PsyX_CDFS_ReadRawSector, in the libcd
 * overlay); a real-time audio sector of the chosen file and channel is
 * decoded here and pushed to PsyCross's XA stream, which resamples it to
 * 44.1 kHz and feeds the software SPU's CD input, where the game's CD volume
 * applies. The decoder follows the public CD-ROM XA format description:
 * 18 sound groups of 128 bytes per sector, 4 or 8 bits per sample, mono or
 * stereo, 37800 or 18900 Hz, four prediction filters.
 *
 * The XA input exists only in the software SPU, so the shim selects it at
 * load time; OPENPETE_SPU_LEGACY=1 keeps the old OpenAL backend (no music). */

extern "C" int PsyX_CDFS_ReadRawSector(int lba, void* dst);
extern "C" int PsyX_CDFS_ImageSectors(void);
extern "C" int PsyX_SPUAL_ConfigureRenderer(int renderer, int idealClip, int referenceClip,
                                            int referenceDither);
extern "C" int PsyX_SPUAL_PushXaFrames(const short* samples, u_int frames, int sourceRate,
                                       int channels);
extern "C" void PsyX_SPUAL_ResetXa(void);
extern "C" void PsyX_SPUAL_SetXaMasterGain(double gain);
extern "C" u_int PsyX_SPUAL_GetQueuedXaFrames(void);
extern "C" void PsyX_SPUSoftware_GetCommonAttr(SpuCommonAttr* attr);
extern "C" void PsyX_SPUSoftware_SetCommonAttr(SpuCommonAttr* attr);

namespace {

struct SoftwareSpuSelect {
	SoftwareSpuSelect()
	{
		const char* legacy = getenv("OPENPETE_SPU_LEGACY");
		if (legacy && *legacy && *legacy != '0')
			return;
		/* 1 = software SPU, exact renderer; the clip and dither settings
		 * only apply to the other renderers. */
		PsyX_SPUAL_ConfigureRenderer(1, 0, 1, 0);
	}
} s_software_spu_select;

enum {
	XA_SECTOR = 2352,
	XA_SUBHEADER = 16,          /* file, channel, submode, coding */
	XA_DATA = 24,               /* Form 2 user data */
	XA_GROUPS = 18,
	XA_GROUP_BYTES = 128,
	XA_MAX_PCM = 18 * 224,      /* 4-bit mono: 18 groups x 8 units x 28 */
	XA_PUMP_CAP = 300,          /* sectors decoded per pump at most */
	XA_LATE_LBA = 150           /* head this far ahead: skip, do not catch up */
};

enum {
	SM_EOR = 0x01, SM_AUDIO = 0x04, SM_FORM2 = 0x20, SM_REALTIME = 0x40, SM_EOF = 0x80
};

const int kXaK0[4] = { 0, 60, 115, 98 };
const int kXaK1[4] = { 0, 0, -52, -55 };

struct XaState {
	int active;
	int cur;                    /* next LBA to read */
	int file, chan;
	int hist[2][2];             /* per channel: previous, one before */
	int log;
	int logged_first;
	unsigned pumps;
	unsigned long long sectors, silence, late, refused, reseeks, image_end;
	int max_lba;
	short pcm[XA_MAX_PCM * 2];
	unsigned char raw[XA_SECTOR];
} s_xa = { 0, 0, 0, 0, {{0, 0}, {0, 0}}, -1, 0, 0, 0, 0, 0, 0, 0, 0, -1, {0}, {0} };

int xa_log_enabled()
{
	if (s_xa.log < 0) {
		const char* v = getenv("OPENPETE_XA_LOG");
		s_xa.log = v && *v && *v != '0';
	}
	return s_xa.log;
}

inline short xa_clamp(int v)
{
	return (short)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
}

/* Decode one unit of 28 samples into out[0], out[step], ... */
void xa_unit(const unsigned char* group, int unit, int bits8, unsigned char param,
             int* hist, short* out, int step)
{
	int shift = param & 0x0F;
	const int filter = (param >> 4) & 0x03;
	if (shift > 12)
		shift = 9;
	const int k0 = kXaK0[filter], k1 = kXaK1[filter];
	const unsigned char* data = group + 16;
	for (int i = 0; i < 28; i++) {
		int s;
		if (bits8) {
			s = (int)(short)(data[i * 4 + unit] << 8);
		} else {
			const unsigned char b = data[i * 4 + (unit >> 1)];
			const int nib = (unit & 1) ? (b >> 4) : (b & 0x0F);
			s = (int)(short)(nib << 12);
		}
		s >>= shift;
		s += (hist[0] * k0 + hist[1] * k1 + 32) >> 6;
		const short v = xa_clamp(s);
		hist[1] = hist[0];
		hist[0] = v;
		out[i * step] = v;
	}
}

/* Decode the sector in s_xa.raw; push its PCM. */
void xa_decode_and_push(unsigned char coding)
{
	const int stereo = (coding & 0x03) == 1;
	const int rate = ((coding >> 2) & 0x03) == 1 ? 18900 : 37800;
	const int bits8 = ((coding >> 4) & 0x03) == 1;
	const int units = bits8 ? 4 : 8;
	short* out = s_xa.pcm;
	unsigned frames = 0;

	for (int g = 0; g < XA_GROUPS; g++) {
		const unsigned char* group = s_xa.raw + XA_DATA + g * XA_GROUP_BYTES;
		/* Unit parameters: 4..7 for 8-bit, 4..11 for 4-bit. */
		if (stereo) {
			for (int u = 0; u < units; u += 2) {
				short* base = out + frames * 2;
				xa_unit(group, u, bits8, group[4 + u], s_xa.hist[0], base, 2);
				xa_unit(group, u + 1, bits8, group[4 + u + 1], s_xa.hist[1], base + 1, 2);
				frames += 28;
			}
		} else {
			for (int u = 0; u < units; u++) {
				xa_unit(group, u, bits8, group[4 + u], s_xa.hist[0], out + frames, 1);
				frames += 28;
			}
		}
	}
	PsyX_SPUAL_PushXaFrames(s_xa.pcm, frames, rate, stereo ? 2 : 1);
}

/* Read and, if it belongs to the stream, play the sector at lba.
 * 0 once the image has ended. */
int xa_take_sector(int lba)
{
	if (!PsyX_CDFS_ReadRawSector(lba, s_xa.raw)) {
		s_xa.image_end++;
		return 0;
	}
	if (lba > s_xa.max_lba)
		s_xa.max_lba = lba;
	const unsigned char* sh = s_xa.raw + XA_SUBHEADER;
	const unsigned char file = sh[0], chan = sh[1], submode = sh[2], coding = sh[3];
	if (s_xa.raw[15] != 2 || !(submode & SM_AUDIO))
		return 1;                       /* data or video: not ours */
	if (file != (unsigned)(s_xa.file & 0xFF) || chan != (unsigned)(s_xa.chan & 0x1F)) {
		s_xa.refused++;
		return 1;                       /* another channel of the interleave */
	}
	if ((coding & 0x03) > 1 || ((coding >> 2) & 0x03) > 1 || ((coding >> 4) & 0x03) > 1) {
		s_xa.refused++;
		return 1;                       /* reserved coding */
	}
	s_xa.sectors++;
	if (xa_log_enabled() && !s_xa.logged_first) {
		s_xa.logged_first = 1;
		fprintf(stderr, "[xa] first sector lba %d: %s %d Hz %d-bit submode %02x\n", lba,
		        (coding & 3) == 1 ? "stereo" : "mono",
		        ((coding >> 2) & 3) == 1 ? 18900 : 37800, ((coding >> 4) & 3) == 1 ? 8 : 4,
		        submode);
	}
	xa_decode_and_push(coding);
	if (xa_log_enabled() && (submode & (SM_EOF | SM_EOR)))
		fprintf(stderr, "[xa] lba %d file %u chan %u submode %02x (end of %s)\n",
		        lba, file, chan, submode, (submode & SM_EOF) ? "file" : "record");
	return 1;
}

} // namespace

/* While openpete speculates (run-ahead, rewind replay), XA is not pumped and a
 * start or stop leaves the live stream alone until the speculation ends; see
 * the SPU state section below. */
static int  spu_speculating(void);
static void spu_note_xa_reset(void);

void PsyX_XA_Start(int sector, int file, int chan)
{
	/* libspu's SpuInit leaves the SPU's CD audio input enabled, and games
	 * (Spyro among them) never set SPU_COMMON_CDMIX themselves; PsyCross's
	 * SpuInit leaves it off, which drops every decoded frame. Harmless
	 * under the legacy backend, which never reads the software SPU. */
	{
		SpuCommonAttr a;
		memset(&a, 0, sizeof(a));
		a.mask = SPU_COMMON_CDMIX;
		a.cd.mix = SPU_ON;
		PsyX_SPUSoftware_SetCommonAttr(&a);
	}
	if (spu_speculating())
		spu_note_xa_reset();
	else
		PsyX_SPUAL_ResetXa();
	memset(s_xa.hist, 0, sizeof(s_xa.hist));
	s_xa.active = 1;
	s_xa.cur = sector;
	s_xa.file = file;
	s_xa.chan = chan;
	s_xa.logged_first = 0;
	s_xa.pumps = 0;
	if (xa_log_enabled())
		fprintf(stderr, "[xa] start lba %d file %d chan %d (image %d sectors)\n",
		        sector, file, chan, PsyX_CDFS_ImageSectors());
}

void PsyX_XA_Stop(void)
{
	if (s_xa.active && xa_log_enabled())
		fprintf(stderr, "[xa] stop at lba %d\n", s_xa.cur);
	s_xa.active = 0;
	if (spu_speculating())
		spu_note_xa_reset();
	else
		PsyX_SPUAL_ResetXa();
}

int PsyX_XA_IsActive(void) { return s_xa.active; }

void PsyX_XA_PumpTo(int end_lba, long long head_f, int frames_per_lba)
{
	(void)head_f; (void)frames_per_lba;
	if (!s_xa.active || spu_speculating())
		return;
	if (xa_log_enabled() && (s_xa.pumps++ % 120) == 0) {
		SpuCommonAttr a;
		memset(&a, 0, sizeof(a));
		PsyX_SPUSoftware_GetCommonAttr(&a);
		fprintf(stderr, "[xa] pump %u: head lba %d, next %d, matched %llu, other %llu, "
		        "queued %u, cdvol %d/%d, cdmix %d, mvol %d/%d\n",
		        s_xa.pumps, end_lba, s_xa.cur, s_xa.sectors, s_xa.refused,
		        (unsigned)PsyX_SPUAL_GetQueuedXaFrames(), a.cd.volume.left, a.cd.volume.right,
		        (int)a.cd.mix, a.mvol.left, a.mvol.right);
	}
	if (end_lba < s_xa.cur) {
		/* The head went back without a new start: follow it. */
		if (s_xa.cur - end_lba > 1) {
			s_xa.reseeks++;
			memset(s_xa.hist, 0, sizeof(s_xa.hist));
			s_xa.cur = end_lba;
		}
		return;
	}
	if (end_lba - s_xa.cur > XA_LATE_LBA) {
		/* Far behind (a long stall): drop the backlog rather than play it. */
		s_xa.late++;
		s_xa.cur = end_lba - 8;
	}
	int budget = XA_PUMP_CAP;
	while (s_xa.cur < end_lba && budget-- > 0) {
		if (!xa_take_sector(s_xa.cur)) {
			s_xa.active = 0;
			return;
		}
		s_xa.cur++;
	}
}

int PsyX_XA_GetCurrentSector(void) { return s_xa.active ? s_xa.cur : -1; }

void PsyX_XA_Stats(unsigned long long* sectors, unsigned long long* silence,
                   unsigned long long* late, unsigned long long* refused,
                   unsigned long long* reseeks)
{
	if (sectors) *sectors = s_xa.sectors;
	if (silence) *silence = s_xa.silence;
	if (late) *late = s_xa.late;
	if (refused) *refused = s_xa.refused;
	if (reseeks) *reseeks = s_xa.reseeks;
}

void PsyX_XA_EndStats(unsigned long long* image_end_pumps, int* max_read_lba, int* image_sectors)
{
	if (image_end_pumps) *image_end_pumps = s_xa.image_end;
	if (max_read_lba) *max_read_lba = s_xa.max_lba;
	if (image_sectors) *image_sectors = PsyX_CDFS_ImageSectors();
}

void PsyX_XA_ForceGain(float linear_gain)
{
	PsyX_SPUAL_SetXaMasterGain(linear_gain < 0.0f ? 1.0 : (double)linear_gain);
}

/* ---- VRAM and present --------------------------------------------------
 * Real: the VRAM snapshot for savestates, and the op and dirty callbacks.
 * The libgpu.c overlay calls openpete_psycross_vram_* after each of its
 * image ops writes PsyCross's vram[]: the op callback keeps openpete's own
 * VRAM model (native_vram.c), the dirty callback names the rect the native
 * renderer re-reads from vram[] (GR_ReadVRAM) into its mirror.
 * TODO stage 2: capture and screenshots read back the present FBO. */

enum { SH_VRAM_W = 1024, SH_VRAM_H = 512 };

/* Same layout as core/renderer/native_vram.c's. */
struct PsyX_VRAMOps {
	void (*load) (int x, int y, int w, int h, const unsigned short* src);
	void (*move) (int src_x, int src_y, int w, int h, int dst_x, int dst_y);
	void (*clear)(int x, int y, int w, int h,
	              unsigned char r, unsigned char g, unsigned char b);
};

static const PsyX_VRAMOps* s_vram_ops;
static void (*s_vram_dirty)(int x, int y, int w, int h);
void PsyX_SetVRAMOpCallbacks(const PsyX_VRAMOps* ops) { s_vram_ops = ops; }
void PsyX_SetVRAMDirtyCallback(void (*cb)(int x, int y, int w, int h)) { s_vram_dirty = cb; }

/* The rect GR_CopyVRAM / GR_ClearVRAM wrote: the destination clamped to VRAM. */
static void sh_vram_dirty(int x, int y, int w, int h)
{
	if (!s_vram_dirty) return;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > SH_VRAM_W) w = SH_VRAM_W - x;
	if (y + h > SH_VRAM_H) h = SH_VRAM_H - y;
	if (w <= 0 || h <= 0) return;
	s_vram_dirty(x, y, w, h);
}

void openpete_psycross_vram_clear(int x, int y, int w, int h,
                                  unsigned char r, unsigned char g, unsigned char b)
{
	if (s_vram_ops && s_vram_ops->clear) s_vram_ops->clear(x, y, w, h, r, g, b);
	sh_vram_dirty(x, y, w, h);
}

void openpete_psycross_vram_load(int x, int y, int w, int h, const unsigned short* src)
{
	if (s_vram_ops && s_vram_ops->load) s_vram_ops->load(x, y, w, h, src);
	sh_vram_dirty(x, y, w, h);
}

void openpete_psycross_vram_move(int sx, int sy, int w, int h, int dx, int dy)
{
	if (s_vram_ops && s_vram_ops->move) s_vram_ops->move(sx, sy, w, h, dx, dy);
	sh_vram_dirty(dx, dy, w, h);
}

unsigned int PsyX_VRAM_GetSize(void) { return SH_VRAM_W * SH_VRAM_H * 2u; }

int PsyX_VRAM_Snapshot(void* dst, unsigned int size)
{
	if (!dst || size != PsyX_VRAM_GetSize()) return -1;
	GR_ReadVRAM((unsigned short*)dst, 0, 0, SH_VRAM_W, SH_VRAM_H);
	return 0;
}

int PsyX_VRAM_Restore(const void* src, unsigned int size)
{
	if (!src || size != PsyX_VRAM_GetSize()) return -1;
	openpete_psycross_vram_load(0, 0, SH_VRAM_W, SH_VRAM_H, (const unsigned short*)src);
	GR_CopyVRAM((unsigned short*)src, 0, 0, SH_VRAM_W, SH_VRAM_H, 0, 0);
	return 0;
}

/* Restores only the rows that differ, each run of them as one rect, so a
 * run-ahead rollback that changed nothing in VRAM uploads nothing. */
int PsyX_VRAM_RestoreDelta(const void* src, unsigned int size)
{
	if (!src || size != PsyX_VRAM_GetSize()) return -1;
	static unsigned short row[SH_VRAM_W];
	const unsigned short* s = (const unsigned short*)src;
	int run = -1;
	for (int y = 0; y <= SH_VRAM_H; y++) {
		int differs = 0;
		if (y < SH_VRAM_H) {
			GR_ReadVRAM(row, 0, y, SH_VRAM_W, 1);
			differs = memcmp(row, s + (size_t)y * SH_VRAM_W, sizeof row) != 0;
		}
		if (differs && run < 0) run = y;
		if (!differs && run >= 0) {
			const unsigned short* p = s + (size_t)run * SH_VRAM_W;
			GR_CopyVRAM((unsigned short*)p, 0, 0, SH_VRAM_W, y - run, 0, run);
			openpete_psycross_vram_load(0, run, SH_VRAM_W, y - run, p);
			run = -1;
		}
	}
	return 0;
}

int  GR_GetPresentSceneSize(int* out_w, int* out_h)
{
	if (out_w) *out_w = 0;
	if (out_h) *out_h = 0;
	return 0;
}
int  GR_ReadPresentSceneRGBA(unsigned char* pixels, int w, int h, unsigned int gl_format)
{
	(void)pixels; (void)w; (void)h; (void)gl_format;
	return 0;
}
void GR_PresentCroppedToWindow(void) {}
int  GR_PresentPBO_RingDepth(void) { return 0; }
int  GR_PresentPBO_Pending(void) { return 0; }
int  GR_PresentPBO_Submit(unsigned int gl_format, int* out_w, int* out_h)
{
	(void)gl_format;
	if (out_w) *out_w = 0;
	if (out_h) *out_h = 0;
	return 0;
}
unsigned char* GR_PresentPBO_Map(int* out_w, int* out_h)
{
	if (out_w) *out_w = 0;
	if (out_h) *out_h = 0;
	return nullptr;
}
void GR_PresentPBO_Unmap(void) {}

/* ---- SPU ---------------------------------------------------------------
 * TODO stage 3: the public SPU plays the games' sound effects through
 * OpenAL; these are openpete's additions around it: speculation for
 * run-ahead, savestate of the SPU, the capture tap for recordings, sample
 * replacement (sfx packs), host buffers for mods and music override. */

/* Real: the SPU main volume as a linear gain, the average of the left and
 * right main volume the game last set, read from the software SPU. Main
 * volume is a sweep-capable register whose fixed mode carries the level
 * halved, so 0x3FFF is full scale (the same scale psyq_SpuSetCommonAttr
 * uses for the music gain). */
float PsyX_SPUAL_GetMasterVolume(void)
{
	SpuCommonAttr a;
	memset(&a, 0, sizeof(a));
	PsyX_SPUSoftware_GetCommonAttr(&a);
	int l = a.mvol.left, r = a.mvol.right;
	if (l < 0) l = 0;
	if (r < 0) r = 0;
	return (float)((l + r) / 2) / 16384.0f;
}

int  PsyX_SPUAL_GetVoiceHead(int voice, PsyX_SPUAL_VoiceHead* out)
{
	(void)voice;
	if (out) memset(out, 0, sizeof *out);
	return 0;
}
int  PsyX_SPUAL_GetVoiceEnvelope(int voice, int* keyed_on)
{
	(void)voice;
	if (keyed_on) *keyed_on = 0;
	return 0;
}
void PsyX_SPUAL_TickEnvelope(int samples) { (void)samples; }

static PsyX_SPUAL_SampleOverrideFn s_sample_override;
void PsyX_SPUAL_SetSampleOverride(PsyX_SPUAL_SampleOverrideFn fn) { s_sample_override = fn; }

const unsigned char* PsyX_SPUAL_MemPtr(unsigned int* size)
{
	if (size) *size = 0;
	return nullptr;
}

/* Real: the length of the ADPCM sample at adpcm, through the block whose
 * flags byte (byte 1) carries END (bit 0); all of avail when none does. */
int  PsyX_SPUAL_SampleByteLength(const unsigned char* adpcm, int avail)
{
	if (!adpcm || avail < 16) return 0;
	int len = 0;
	while (len + 16 <= avail) {
		const unsigned char flags = adpcm[len + 1];
		len += 16;
		if (flags & 0x01) break;
	}
	return len;
}

/* Real: decode SPU ADPCM, 16-byte blocks of 28 samples each, until a block
 * flagged END or len runs out. loop_start is the sample index of the last
 * block flagged LOOP_START (bit 2), loop_len the samples from there to the
 * end when the END block also flags REPEAT (bit 1), else 0. */
int  PsyX_SPUAL_DecodeSample(const unsigned char* adpcm, int len, short* out,
                             int* loop_start, int* loop_len)
{
	static const int k_f0[5] = { 0, 60, 115, 98, 122 };
	static const int k_f1[5] = { 0, 0, -52, -55, -60 };
	int s1 = 0, s2 = 0, n = 0, ls = 0, repeat = 0;
	if (loop_start) *loop_start = 0;
	if (loop_len) *loop_len = 0;
	if (!adpcm || !out) return 0;
	for (int off = 0; off + 16 <= len; off += 16) {
		const unsigned char* b = adpcm + off;
		int shift = b[0] & 0x0F;
		int filter = (b[0] >> 4) & 0x07;
		if (shift > 12) shift = 9;
		if (filter > 4) filter = 4;
		const unsigned char flags = b[1];
		if (flags & 0x04) ls = n;
		for (int i = 0; i < 28; i++) {
			int nib = (b[2 + i / 2] >> ((i & 1) * 4)) & 0x0F;
			int s = (int)(short)(nib << 12) >> shift;
			s += (s1 * k_f0[filter] + s2 * k_f1[filter] + 32) >> 6;
			if (s > 32767) s = 32767;
			if (s < -32768) s = -32768;
			out[n++] = (short)s;
			s2 = s1;
			s1 = s;
		}
		if (flags & 0x01) {
			repeat = (flags & 0x02) != 0;
			break;
		}
	}
	if (repeat) {
		if (loop_start) *loop_start = ls;
		if (loop_len) *loop_len = n - ls;
	}
	return n;
}

void PsyX_SPUAL_StopOrphans(void) {}

/* ---- SPU state: savestates, rewind and run-ahead ------------------------
 * Real, for the software SPU (the default; OPENPETE_SPU_LEGACY=1 keeps the
 * old backend, which saves nothing, as before).
 *
 * A state is the software core's record (voices, registers, reverb position,
 * SPU-RAM heap; PsyX_SPUSoftware.cpp overlay), libspu's key-on bits (libspu.c
 * overlay) and the XA stream's position, behind a small header. SPU RAM goes
 * separately through the Mem calls, which openpete uses for state files only.
 *
 * Unlike tyscorp's PsyCross, this core is rendered by the audio thread as the
 * device asks, not by the game's ticks. So speculation cannot render ahead
 * and drop the frames; instead PsyX_SPUAL_Speculate(1) takes the core's lock,
 * which stops the audio thread for the few milliseconds the speculated ticks
 * take, and XA is not pumped meanwhile. Run-ahead (a speculation straight
 * after a state save) also keeps a copy of the state and puts it back when the
 * speculation is not adopted, before letting the audio thread go; the quiet
 * rollback openpete makes next then has nothing left to do and is skipped.
 * Restoring the saved record there instead would also undo the sound the
 * device played in between, and repeat it. A rewind (a speculation straight
 * after a restore) replays ticks that are the timeline, so it keeps them. */

extern "C" {
unsigned int PsyX_SPUSoftware_CoreStateSize(void);
int  PsyX_SPUSoftware_CoreSave(void* dst, unsigned int size);
int  PsyX_SPUSoftware_CoreRestore(const void* src, unsigned int size);
unsigned int PsyX_SPUSoftware_CoreRamSize(void);
int  PsyX_SPUSoftware_CoreRamSave(void* dst, unsigned int size);
int  PsyX_SPUSoftware_CoreRamRestore(const void* src, unsigned int size);
void PsyX_SPUSoftware_CoreLock(void);
void PsyX_SPUSoftware_CoreUnlock(void);
unsigned int PsyX_Libspu_GetKeyedOn(void);
void PsyX_Libspu_SetKeyedOn(unsigned int bits);
}

namespace {

struct SpuStateHeader {
	unsigned int magic;         /* 'OPSH' */
	unsigned int version;
	unsigned int keyed_on;
	int xa_active, xa_cur, xa_file, xa_chan;
	int xa_hist[2][2];
};
const unsigned int kSpuStateMagic = 0x4F505348u;
const unsigned int kSpuStateVersion = 1u;

enum SpuLastOp { SPU_OP_NONE, SPU_OP_SAVE, SPU_OP_RESTORE };

struct SpuSpec {
	int depth;                  /* nested Speculate(1) calls */
	int runahead;               /* the outermost one keeps a copy to roll back */
	int xa_reset_pending;       /* an XA start or stop while speculating */
	int skip_quiet;             /* the next quiet restore was already applied */
	SpuLastOp last_op;
	unsigned char* backup;
	unsigned int backup_size;
} s_spec = { 0, 0, 0, 0, SPU_OP_NONE, nullptr, 0 };

} // namespace

static int  spu_speculating(void) { return s_spec.depth > 0; }
static void spu_note_xa_reset(void) { s_spec.xa_reset_pending = 1; }

namespace {

bool software_spu()
{
	const char* legacy = getenv("OPENPETE_SPU_LEGACY");
	return !(legacy && *legacy && *legacy != '0');
}

unsigned int spu_state_size()
{
	static const unsigned int size =
		software_spu() ? (unsigned int)sizeof(SpuStateHeader) + PsyX_SPUSoftware_CoreStateSize() : 0u;
	return size;
}

int spu_state_save(void* dst, unsigned int size)
{
	SpuStateHeader* h = (SpuStateHeader*)dst;
	memset(h, 0, sizeof(*h));
	h->magic = kSpuStateMagic;
	h->version = kSpuStateVersion;
	PsyX_SPUSoftware_CoreLock();
	h->keyed_on = PsyX_Libspu_GetKeyedOn();
	h->xa_active = s_xa.active;
	h->xa_cur = s_xa.cur;
	h->xa_file = s_xa.file;
	h->xa_chan = s_xa.chan;
	memcpy(h->xa_hist, s_xa.hist, sizeof(h->xa_hist));
	const int rc = PsyX_SPUSoftware_CoreSave((unsigned char*)dst + sizeof(*h),
	                                         size - (unsigned int)sizeof(*h));
	PsyX_SPUSoftware_CoreUnlock();
	return rc;
}

int spu_state_restore(const void* src, unsigned int size)
{
	const SpuStateHeader* h = (const SpuStateHeader*)src;
	if (h->magic != kSpuStateMagic || h->version != kSpuStateVersion)
		return -1;
	PsyX_SPUSoftware_CoreLock();
	const int rc = PsyX_SPUSoftware_CoreRestore((const unsigned char*)src + sizeof(*h),
	                                            size - (unsigned int)sizeof(*h));
	if (rc == 0) {
		PsyX_Libspu_SetKeyedOn(h->keyed_on);
		s_xa.active = h->xa_active;
		s_xa.cur = h->xa_cur;
		s_xa.file = h->xa_file;
		s_xa.chan = h->xa_chan;
		memcpy(s_xa.hist, h->xa_hist, sizeof(s_xa.hist));
	}
	PsyX_SPUSoftware_CoreUnlock();
	return rc;
}

} // namespace

void PsyX_SPUAL_Speculate(int on, int commit)
{
	if (!spu_state_size())
		return;
	if (on) {
		if (s_spec.depth++ > 0)
			return;
		PsyX_SPUSoftware_CoreLock();
		s_spec.xa_reset_pending = 0;
		s_spec.runahead = s_spec.last_op == SPU_OP_SAVE;
		if (s_spec.runahead) {
			const unsigned int size = spu_state_size();
			if (s_spec.backup_size != size) {
				free(s_spec.backup);
				s_spec.backup = (unsigned char*)malloc(size);
				s_spec.backup_size = s_spec.backup ? size : 0;
			}
			if (!s_spec.backup || spu_state_save(s_spec.backup, size) != 0)
				s_spec.runahead = 0;
		}
		return;
	}
	if (s_spec.depth == 0 || --s_spec.depth > 0)
		return;
	if (s_spec.runahead && !commit) {
		/* Not adopted: the committed ticks will run these again. */
		spu_state_restore(s_spec.backup, s_spec.backup_size);
		s_spec.xa_reset_pending = 0;
		s_spec.skip_quiet = 1;
	} else if (s_spec.xa_reset_pending) {
		/* The speculated ticks are the timeline: their XA start or stop
		 * now reaches the stream. */
		PsyX_SPUAL_ResetXa();
		s_spec.xa_reset_pending = 0;
	}
	s_spec.runahead = 0;
	PsyX_SPUSoftware_CoreUnlock();
}

unsigned int PsyX_SPUAL_StateSize(void) { return spu_state_size(); }

int PsyX_SPUAL_SnapshotState(void* dst, unsigned int size)
{
	if (size != spu_state_size()) return -1;
	s_spec.last_op = SPU_OP_SAVE;
	s_spec.skip_quiet = 0;
	if (size == 0) return 0;
	return dst ? spu_state_save(dst, size) : -1;
}

int PsyX_SPUAL_RestoreStateEx(const void* src, unsigned int size, int quiet_al)
{
	if (size != spu_state_size()) return -1;
	s_spec.last_op = SPU_OP_RESTORE;
	if (size == 0) return 0;
	if (quiet_al && s_spec.skip_quiet) {
		s_spec.skip_quiet = 0;
		return 0;
	}
	s_spec.skip_quiet = 0;
	if (!src || spu_state_restore(src, size) != 0) {
		if (xa_log_enabled())
			fprintf(stderr, "[xa] state restore refused (%u bytes, quiet %d)\n", size, quiet_al);
		return -1;
	}
	/* Frames already queued belong to the old position; the pump refills
	 * from the restored one. */
	PsyX_SPUAL_ResetXa();
	if (xa_log_enabled() && !quiet_al) {
		SpuCommonAttr a;
		memset(&a, 0, sizeof(a));
		PsyX_SPUSoftware_GetCommonAttr(&a);
		fprintf(stderr, "[xa] state restored: stream %s at lba %d, cdvol %d/%d, cdmix %d, mvol %d/%d\n",
		        s_xa.active ? "on" : "off", s_xa.cur, a.cd.volume.left, a.cd.volume.right,
		        (int)a.cd.mix, a.mvol.left, a.mvol.right);
	}
	return 0;
}

int PsyX_SPUAL_RestoreState(const void* src, unsigned int size)
{
	return PsyX_SPUAL_RestoreStateEx(src, size, 0);
}

unsigned int PsyX_SPUAL_MemSize(void)
{
	return software_spu() ? PsyX_SPUSoftware_CoreRamSize() : 0u;
}

int PsyX_SPUAL_SnapshotMem(void* dst, unsigned int size)
{
	if (size != PsyX_SPUAL_MemSize()) return -1;
	return size == 0 ? 0 : PsyX_SPUSoftware_CoreRamSave(dst, size);
}

int PsyX_SPUAL_RestoreMem(const void* src, unsigned int size)
{
	if (size != PsyX_SPUAL_MemSize()) return -1;
	return size == 0 ? 0 : PsyX_SPUSoftware_CoreRamRestore(src, size);
}

void PsyX_SPUAL_SetCapture(int on) { (void)on; }
int  PsyX_SPUAL_CaptureActive(void) { return 0; }
int  PsyX_SPUAL_CaptureDrain(short* out, int max_frames) { (void)out; (void)max_frames; return 0; }
void PsyX_SPUAL_CaptureStats(unsigned long long* produced, unsigned long long* dropped)
{
	if (produced) *produced = 0;
	if (dropped) *dropped = 0;
}
void PsyX_SPUAL_CaptureResetStats(void) {}
void PsyX_SPUAL_CDInputStats(unsigned long long* frames, unsigned long long* starved)
{
	if (frames) *frames = 0;
	if (starved) *starved = 0;
}
void PsyX_SPUAL_FeatureStats(unsigned long long* reverb_cycles, unsigned long long* reverb_in,
                             unsigned long long* noise, unsigned long long* pmon,
                             unsigned long long* sweep)
{
	unsigned long long* p[] = { reverb_cycles, reverb_in, noise, pmon, sweep };
	for (unsigned long long* q : p) if (q) *q = 0;
}
void PsyX_SPUAL_HostStats(unsigned long long* plays, unsigned long long* clip_frames,
                          unsigned long long* stream_frames)
{
	unsigned long long* p[] = { plays, clip_frames, stream_frames };
	for (unsigned long long* q : p) if (q) *q = 0;
}

int  PsyX_SPUAL_HostBufferCreate(const short* pcm, int frames, int channels, unsigned int rate)
{
	(void)pcm; (void)frames; (void)channels; (void)rate;
	return -1;
}
int  PsyX_SPUAL_HostPlay(int buffer, float gain, int persist)
{
	(void)buffer; (void)gain; (void)persist;
	return -1;
}
void PsyX_SPUAL_HostStopAll(void) {}
void PsyX_SPUAL_HostStreamStart(int channels, unsigned int rate) { (void)channels; (void)rate; }
void PsyX_SPUAL_HostStreamStop(void) {}
int  PsyX_SPUAL_HostStreamSpace(void) { return 0; }
int  PsyX_SPUAL_HostStreamPush(const short* pcm, int frames) { (void)pcm; (void)frames; return 0; }
void PsyX_SPUAL_HostStreamSetGain(float gain) { (void)gain; }

/* ---- the feed ----------------------------------------------------------
 * TODO stage 3: the public PsyCross hands its mix straight to OpenAL; the
 * private feed's pacing, drift correction and diagnostics are absent. */

void PsyX_SPUFeed_GetStats(PsyX_SPUFeed_Stats* out)
{
	if (out) memset(out, 0, sizeof *out);   /* device PSYX_SPUFEED_DEV_NONE */
}
int  PsyX_SPUFeed_GetEvents(PsyX_SPUFeed_Event* out, int max,
                            unsigned long long* total, unsigned long long* skipped)
{
	(void)out; (void)max;
	if (total) *total = 0;
	if (skipped) *skipped = 0;
	return 0;
}
const char* PsyX_SPUFeed_EventName(int kind) { (void)kind; return "?"; }

void      PsyX_SPUFeed_SetNominalRate(double rate) { (void)rate; }
void      PsyX_SPUFeed_NoteSimSlips(unsigned long long periods) { (void)periods; }
void      PsyX_SPUFeed_NoteSimLag(double periods) { (void)periods; }
void      PsyX_SPUFeed_SetHold(int on) { (void)on; }
void      PsyX_SPUFeed_SetTap(const char* path) { (void)path; }
void      PsyX_SPUFeed_SetTone(double hz) { (void)hz; }
void      PsyX_SPUFeed_Simulate(double drift, unsigned int seed, double start_stall)
{
	(void)drift; (void)seed; (void)start_stall;
}
void      PsyX_SPUFeed_SetPhase(int phase, const char* name, int tag) { (void)phase; (void)name; (void)tag; }
void      PsyX_SPUFeed_SetLog(const char* path) { (void)path; }
void      PsyX_SPUFeed_Consume(void) {}
int       PsyX_SPUFeed_Simulated(void) { return 0; }
void      PsyX_SPUFeed_SimRunTo(long long now_ns) { (void)now_ns; }
long long PsyX_SPUFeed_WakePeriodNs(void) { return 5000000; }   /* the consumer's wake: 5 ms */
double    PsyX_SPUFeed_SimProducerDelay(long long now_ns) { (void)now_ns; return 0.0; }

/* ---- host hooks PsyCross calls --------------------------------------
 * The public PsyCross comes from a Silent Hill port, whose PC layer supplies
 * these: replacement ("modern") meshes and a fast-forward flag. openpete has
 * neither, so: no modern meshes, and the modern shaders are the standard
 * ones, compiled from the same sources PsyCross passes in (PsyCross builds
 * four programs from them at start-up, so they must be real). */

int g_PcFastForward = 0;

unsigned int GR_Shader_Compile(const char* source);   /* PsyX_render.h, C linkage */

static const char* s_modern_src[4];

void Pc_ModernShader_Initialise(const char* s4, const char* s8, const char* s16, const char* s32)
{
	s_modern_src[0] = s4;
	s_modern_src[1] = s8;
	s_modern_src[2] = s16;
	s_modern_src[3] = s32;
}

/* TexFormat: 0 = 4-bit, 1 = 8-bit, 2 = 16-bit, 3 = 32-bit RGBA. */
unsigned int Pc_ModernShader_Get(int texFormat)
{
	if (texFormat < 0 || texFormat > 3 || !s_modern_src[texFormat])
		return 0;
	return GR_Shader_Compile(s_modern_src[texFormat]);
}

void Pc_ModernVertex_Upload(const void* vertices, int count) { (void)vertices; (void)count; }

/* 0: no modern mesh for this handle, so PsyCross draws nothing extra. */
int  Pc_ModernMesh_PrepareDraw(unsigned int handle, void* binding)
{
	(void)handle; (void)binding;
	return 0;
}
void Pc_ModernMesh_ApplyLighting(unsigned int handle, unsigned int shader) { (void)handle; (void)shader; }

} /* extern "C" */
