// Fuzz ROM identification and merging through libmt32emu's public APIs:
//   C API (c_interface.h): mt32emu_identify_rom_data, plus a context's rom info query;
//   C++ API (ROMInfo.h):   ROMImage::makeROMImage(File*), makeROMImage(File*, romInfos),
//                          makeROMImage(File*, File*) (split-dump merge, mergeROMImages).
// These hash the data (File.cpp / sha1), look it up in ROMInfo, and for split ROM dumps
// interleave/concatenate the two halves.
//
// mt32emu_add_rom_data / mt32emu_merge_and_add_rom_data are NOT called: for unidentified data
// c_interface.cpp addROMFiles() leaks the ArrayFile it news (ROMImage does not own it), so every
// input would leak and the target would die of RSS growth instead of fuzzing. The same
// identification/merge code is reached through the C++ API with harness-owned ArrayFiles.
//
// Input layout: byte 0 picks the machine id passed to identify (or none), bytes 1..2 the split
// point; the rest is split into two blobs (part1, part2). NULL digests make the library compute
// the SHA1 itself, as a frontend loading ROM files from disk does.
//
// State: a fresh context per input; nothing is kept across inputs.
#include <cstddef>
#include <cstdint>
#include <cstdarg>

#include <mt32emu/mt32emu.h>
#include <mt32emu/c_interface/c_interface.h>

namespace {

mt32emu_report_handler_version MT32EMU_C_CALL getVersionID(mt32emu_report_handler_i) {
	return MT32EMU_REPORT_HANDLER_VERSION_0;
}

void MT32EMU_C_CALL silentPrintDebug(void *, const char *, va_list) {}
void MT32EMU_C_CALL silentLCD(void *, const char *) {}

mt32emu_report_handler_i_v0 makeHandler() {
	mt32emu_report_handler_i_v0 h = {};
	h.getVersionID = getVersionID;
	h.printDebug = silentPrintDebug;
	h.showLCDMessage = silentLCD;
	return h;
}

const mt32emu_report_handler_i_v0 HANDLER = makeHandler();

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	if (size < 3) return -1;

	const char *machineIds[32];
	size_t machineCount = mt32emu_get_machine_ids(machineIds, 32);
	if (machineCount > 32) machineCount = 32;
	const char *machineId = NULL;
	if (machineCount > 0 && data[0] < machineCount) machineId = machineIds[data[0]];

	const mt32emu_bit8u *body = data + 3;
	const size_t bodySize = size - 3;
	size_t split = (size_t(data[1]) << 8 | data[2]);
	if (split > bodySize) split = bodySize;
	const mt32emu_bit8u *part1 = body;
	const size_t part1Size = split;
	const mt32emu_bit8u *part2 = body + split;
	const size_t part2Size = bodySize - split;

	mt32emu_rom_info romInfo;
	mt32emu_identify_rom_data(&romInfo, body, bodySize, machineId);
	mt32emu_identify_rom_data(&romInfo, part1, part1Size, NULL);

	mt32emu_report_handler_i handler;
	handler.v0 = &HANDLER;
	mt32emu_context ctx = mt32emu_create_context(handler, NULL);
	if (ctx == NULL) return 0;
	mt32emu_get_rom_info(ctx, &romInfo);
	mt32emu_free_context(ctx);

	MT32Emu::ArrayFile whole(body, bodySize);
	MT32Emu::ArrayFile file1(part1, part1Size);
	MT32Emu::ArrayFile file2(part2, part2Size);
	const MT32Emu::ROMImage *image = MT32Emu::ROMImage::makeROMImage(&whole);
	if (image != NULL) {
		(void)image->getROMInfo();
		(void)image->isFileUserProvided();
		MT32Emu::ROMImage::freeROMImage(image);
	}
	image = MT32Emu::ROMImage::makeROMImage(&whole, MT32Emu::ROMInfo::getPartialROMInfos());
	if (image != NULL) MT32Emu::ROMImage::freeROMImage(image);
	image = MT32Emu::ROMImage::makeROMImage(&file1, &file2);
	if (image != NULL) {
		(void)image->getROMInfo();
		MT32Emu::ROMImage::freeROMImage(image);
	}
	return 0;
}
