// Fuzz the MT-32 emulator through its MIDI byte-stream entry point:
//   DefaultMidiStreamParser::parseStream -> Synth::playMsg / playSysex -> Synth::render.
//
// Input layout: byte 0 selects the emulated machine (old-gen MT-32 1.07, new-gen MT-32 2.07,
// CM-32L 1.02), the renderer type (16-bit / float) and the analog output mode. The rest is a raw
// MIDI byte stream (short messages, running status, Roland SysEx with checksums) that is fed to
// the parser in chunks, with a short render after every chunk so queued events are processed and
// partials/LA32/reverb/analog code runs.
//
// The real ROMs are copyrighted and only accepted by SHA1, so - exactly like upstream's own tests
// (mt32emu/src/test/FakeROMs.cpp) - we build fake, all-zero ROM images in memory under the known
// digests via ArrayFile(data, size, sha1). As in upstream's tests the SysEx max tables are filled
// with 0x7f so SysEx writes are not all clamped to 0. ROM bytes never come from the fuzz input:
// ROMs are trusted inputs (accepted only on a SHA1 match).
//
// State: fake ROM images are built once and are read-only; the Synth is created/opened/closed per
// input, so each input's result depends only on that input.
#include <cstddef>
#include <cstdint>
#include <cstdarg>
#include <cstring>

#include <mt32emu/mt32emu.h>

using namespace MT32Emu;

namespace {

class SilentReportHandler : public ReportHandler {
public:
	void printDebug(const char *, va_list) {}
	void showLCDMessage(const char *) {}
};

struct MachineDef {
	const char *controlShortName;
	const char *pcmShortName;
	// Offsets of rhythmMaxTable, patchMaxTable, systemMaxTable, timbreMaxTable
	// (ControlROMMaps[] in mt32emu/src/Synth.cpp).
	Bit32u rhythmMax, patchMax, systemMax, timbreMax;
};

const MachineDef MACHINES[] = {
	{"ctrl_mt32_1_07", "pcm_mt32", 0x523C, 0x5248, 0x5258, 0x51F4},
	{"ctrl_mt32_2_07", "pcm_mt32", 0x48B9, 0x48BD, 0x48D6, 0x48ED},
	{"ctrl_cm32l_1_02", "pcm_cm32l", 0x48CB, 0x48CF, 0x48E8, 0x48FF},
};
const size_t MACHINE_COUNT = sizeof(MACHINES) / sizeof(MACHINES[0]);

struct FakeROMSet {
	const ROMImage *control;
	const ROMImage *pcm;
};

FakeROMSet romSets[MACHINE_COUNT];

const ROMInfo *findROMInfo(const char *shortName) {
	for (const ROMInfo * const *ri = ROMInfo::getAllROMInfos(); *ri != NULL; ri++) {
		if (!strcmp(shortName, (*ri)->shortName)) return *ri;
	}
	return NULL;
}

const ROMImage *makeFake(const ROMInfo *info, const MachineDef *def) {
	Bit8u *data = new Bit8u[info->fileSize];
	memset(data, 0, info->fileSize);
	if (def != NULL) {
		memset(data + def->rhythmMax, 0x7f, 4);
		memset(data + def->patchMax, 0x7f, 16);
		memset(data + def->systemMax, 0x7f, 23);
		memset(data + def->timbreMax, 0x7f, 72);
	}
	// Intentionally kept for the process lifetime (read-only, shared by all inputs).
	File *file = new ArrayFile(data, info->fileSize, info->sha1Digest);
	return ROMImage::makeROMImage(file);
}

void initROMs() {
	for (size_t i = 0; i < MACHINE_COUNT; i++) {
		const ROMInfo *ctrl = findROMInfo(MACHINES[i].controlShortName);
		const ROMInfo *pcm = findROMInfo(MACHINES[i].pcmShortName);
		romSets[i].control = ctrl ? makeFake(ctrl, &MACHINES[i]) : NULL;
		romSets[i].pcm = pcm ? makeFake(pcm, NULL) : NULL;
	}
}

const Bit32u RENDER_FRAMES = 256;
const size_t MAX_CHUNKS = 64;

} // namespace

extern "C" int LLVMFuzzerInitialize(int *, char ***) {
	initROMs();
	return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	if (size < 1) return -1;
	static bool initialised = false;
	if (!initialised) {
		if (romSets[0].control == NULL) initROMs();
		initialised = true;
	}

	const Bit8u selector = data[0];
	const FakeROMSet &roms = romSets[(selector & 0x03) % MACHINE_COUNT];
	if (roms.control == NULL || roms.pcm == NULL) return 0;
	const bool useFloat = (selector & 0x04) != 0;
	static const AnalogOutputMode modes[] = {
		AnalogOutputMode_DIGITAL_ONLY, AnalogOutputMode_COARSE,
		AnalogOutputMode_ACCURATE, AnalogOutputMode_OVERSAMPLED
	};
	const AnalogOutputMode mode = modes[(selector >> 3) & 0x03];
	// Chunk size for feeding the parser: 1..32 bytes, so SysEx and running status get split.
	const size_t chunkSize = ((selector >> 5) & 0x07) * 4 + 4;

	SilentReportHandler handler;
	Synth synth(&handler);
	synth.selectRendererType(useFloat ? RendererType_FLOAT : RendererType_BIT16S);
	if (!synth.open(*roms.control, *roms.pcm, mode)) return 0;

	DefaultMidiStreamParser parser(synth);
	static Bit16s intBuf[RENDER_FRAMES * 2 * 2];
	static float floatBuf[RENDER_FRAMES * 2 * 2];

	const Bit8u *stream = data + 1;
	size_t remaining = size - 1;
	size_t chunks = 0;
	while (remaining > 0) {
		size_t n = remaining < chunkSize ? remaining : chunkSize;
		parser.parseStream(stream, Bit32u(n));
		stream += n;
		remaining -= n;
		if (chunks++ < MAX_CHUNKS) {
			if (useFloat) synth.render(floatBuf, RENDER_FRAMES);
			else synth.render(intBuf, RENDER_FRAMES);
		}
	}
	// Drain whatever is still queued.
	if (useFloat) synth.render(floatBuf, RENDER_FRAMES);
	else synth.render(intBuf, RENDER_FRAMES);
	synth.close();
	return 0;
}
