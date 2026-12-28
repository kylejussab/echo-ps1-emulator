// CardFormat: building, reading and editing raw 128 KB memory card images. No emulator state, no files.
// What is checked: a blank card is valid and empty (15 free blocks, no saves, "MC" header), inserting 1 and 3 block saves (lowest free blocks,
// chain, names, title and icon frame count), extracting a save gives back exactly what was inserted, refusals (same name twice, not enough free
// blocks, wrong-sized file) leave the card untouched, deleting frees every block of the chain, and freed blocks are reused.
#include "savedata/MemoryCardFormat.h"
#include "support/echo_check.h"
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>

using echo_check::check;
using echo_check::checkEqual;

namespace {

// A synthetic .mcs file: a directory frame holding the size and name, then blockCount blocks. The first block starts with a title frame.
std::vector<uint8_t> makeSave(const char* filename, int blockCount, uint8_t fillByte) {
	std::vector<uint8_t> save(MemoryCardFormat::kFrameSize + blockCount * MemoryCardFormat::kBlockSize, fillByte);

	for (size_t index = 0; index < MemoryCardFormat::kFrameSize; index++) save[index] = 0;

	const uint32_t sizeBytes = blockCount * MemoryCardFormat::kBlockSize;
	save[4] = sizeBytes & 0xFF;
	save[5] = (sizeBytes >> 8) & 0xFF;
	save[6] = (sizeBytes >> 16) & 0xFF;
	for (int index = 0; filename[index] != 0; index++) save[0x0A + index] = filename[index];

	uint8_t* titleFrame = &save[MemoryCardFormat::kFrameSize];
	for (size_t index = 0; index < MemoryCardFormat::kFrameSize; index++) titleFrame[index] = 0;
	titleFrame[0] = 'S';
	titleFrame[1] = 'C';
	titleFrame[2] = 0x11;
	titleFrame[4] = 0x82;
	titleFrame[5] = 0x60; // "A" in Shift-JIS
	return save;
}

void checkBlankCard() {
	const std::vector<uint8_t> image = MemoryCardFormat::createBlankImage();
	std::string problem;

	check(MemoryCardFormat::isValidImage(image, &problem), "a blank card is valid", problem);
	checkEqual(MemoryCardFormat::countFreeBlocks(image), 15, "a blank card has 15 free blocks");
	check(MemoryCardFormat::listSaves(image).empty(), "a blank card has no saves", "listSaves returned entries");
	check(!MemoryCardFormat::isValidImage(std::vector<uint8_t>(MemoryCardFormat::kImageSize, 0)), "an all-zero (unformatted) card is not valid", "it was accepted");
	check(!MemoryCardFormat::isValidImage(std::vector<uint8_t>(1000, 0)), "an image of the wrong size is not valid", "it was accepted");
}

void checkInsertListExtractDelete() {
	std::vector<uint8_t> image = MemoryCardFormat::createBlankImage();
	std::string problem;

	const std::vector<uint8_t> saveOne = makeSave("BASCUS-94426ONE", 1, 0x11);
	const std::vector<uint8_t> saveThree = makeSave("BASCUS-94426THREE", 3, 0x33);

	check(MemoryCardFormat::insertSave(image, saveOne, &problem), "inserting a 1 block save works", problem);
	check(MemoryCardFormat::insertSave(image, saveThree, &problem), "inserting a 3 block save works", problem);
	checkEqual(MemoryCardFormat::countFreeBlocks(image), 11, "11 blocks are free after inserting 4 blocks");

	std::vector<MemoryCardFormat::SaveEntry> saves = MemoryCardFormat::listSaves(image);
	checkEqual(saves.size(), 2, "two saves are listed");
	if (saves.size() != 2) return;

	check(saves[0].filename == "BASCUS-94426ONE" && saves[0].blocks.size() == 1, "the 1 block save is listed with its name and 1 block", "name " + saves[0].filename);
	check(saves[1].filename == "BASCUS-94426THREE" && saves[1].blocks.size() == 3, "the 3 block save is listed with its name and 3 blocks", "name " + saves[1].filename);
	check(saves[0].firstBlock == 1 && saves[1].firstBlock == 2, "saves go into the lowest free blocks (1, then 2 to 4)", "first blocks " + std::to_string(saves[0].firstBlock) + " and " + std::to_string(saves[1].firstBlock));
	check(saves[0].title == "A" && saves[0].iconFrameCount == 1, "the title text and icon frame count are read from the title frame", "title '" + saves[0].title + "', frames " + std::to_string(saves[0].iconFrameCount));
	const std::vector<uint8_t> extracted = MemoryCardFormat::extractSave(image, saves[1].firstBlock);
	check(extracted.size() == saveThree.size() && std::equal(extracted.begin() + MemoryCardFormat::kFrameSize, extracted.end(), saveThree.begin() + MemoryCardFormat::kFrameSize), "an extracted save's blocks are byte for byte what was inserted", "the block data differs");
	check(extracted.size() > 0x1F && std::equal(extracted.begin() + 4, extracted.begin() + 8, saveThree.begin() + 4) && std::equal(extracted.begin() + 0x0A, extracted.begin() + 0x1F, saveThree.begin() + 0x0A), "an extracted save's directory frame carries the same size and name", "the size or name differs");
	check(MemoryCardFormat::extractSave(image, 9).empty(), "extracting from a block that is not the start of a save gives nothing", "got bytes");

	check(MemoryCardFormat::deleteSave(image, saves[1].firstBlock), "deleting the 3 block save works", "refused");
	checkEqual(MemoryCardFormat::countFreeBlocks(image), 14, "all 3 of its blocks are free again");
	checkEqual(MemoryCardFormat::listSaves(image).size(), 1, "one save is left");
	check(!MemoryCardFormat::deleteSave(image, saves[1].firstBlock), "deleting it a second time is refused", "accepted");

	check(MemoryCardFormat::insertSave(image, makeSave("BASCUS-94426NEW", 2, 0x77), &problem), "a new save fits into the freed blocks", problem);
	check(MemoryCardFormat::isValidImage(image, &problem), "the card is still valid after all of that", problem);
}

void checkRefusals() {
	std::vector<uint8_t> image = MemoryCardFormat::createBlankImage();
	std::string problem;

	MemoryCardFormat::insertSave(image, makeSave("BASCUS-94426ONE", 1, 0x11));
	const std::vector<uint8_t> before = image;

	check(!MemoryCardFormat::insertSave(image, makeSave("BASCUS-94426ONE", 1, 0x22), &problem), "a save with a name already on the card is refused", "accepted");
	check(!problem.empty(), "a refusal gives a reason", "reason was empty");
	check(!MemoryCardFormat::insertSave(image, makeSave("BASCUS-94426BIG", 15, 0x55), &problem), "a save bigger than the free space is refused", "accepted");

	std::vector<uint8_t> truncated = makeSave("BASCUS-94426CUT", 2, 0x44);
	truncated.resize(truncated.size() - 1);
	check(!MemoryCardFormat::insertSave(image, truncated, &problem), "a file shorter than its header says is refused", "accepted");

	check(image == before, "refused inserts change nothing", "the card changed");
}

} // namespace

int main() {
	checkBlankCard();
	checkInsertListExtractDelete();
	checkRefusals();
	return echo_check::finish();
}