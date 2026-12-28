#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <libchdr/cdrom.h>
#include "Disc.h"

namespace {

/// @brief One track's entry in a CHD's metadata, a line of text such as "TRACK:2 TYPE:AUDIO SUBTYPE:NONE FRAMES:450 PREGAP:150 PGTYPE:VAUDIO PGSUB:NONE POSTGAP:0".
struct ChdTrackMetadata {
	int trackNumber = 0;
	std::string type;
	int frames = 0;                 // frames stored in the CHD for this track (the pregap included when it is stored)
	int pregap = 0;
	bool pregapIsStored = false;    // PGTYPE starts with V: the pregap is the first frames of the track. Otherwise it is virtual and takes no space in the CHD.
};


bool parseChdTrackMetadata(const char* text, ChdTrackMetadata& metadata) {
	// Each %s can be as long as the whole text, so the buffers are as big as the text buffer the caller reads into
	char type[256], subtype[256], pregapType[256], pregapSubtype[256];
	int postgap = 0;

	const int fieldsRead = std::sscanf(text, CDROM_TRACK_METADATA2_FORMAT, &metadata.trackNumber, type, subtype, &metadata.frames, &metadata.pregap, pregapType, pregapSubtype, &postgap);
	if (fieldsRead != 8) {
		return false;
	}

	metadata.type = type;
	metadata.pregapIsStored = pregapType[0] == 'V';
	return true;
}


bool hasChdExtension(const std::string& path) {
	std::string extension = std::filesystem::path(path).extension().string();
	std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character) { return std::tolower(character); });
	return extension == ".chd";
}

} // namespace


Disc::~Disc() {
	unload();
}


bool Disc::load(const std::string& path, bool announce) {
	if (path.empty()) {
		std::cout << "CDROM: Drive is empty. Booting to BIOS shell." << std::endl;
		return false;
	}

	unload();

	const bool parsed = hasChdExtension(path) ? parseChd(path) : parseCue(path);
	if (!parsed) {
		return false;
	}

	if (announce) {
		printInsertedDisc();
	}

	return true;
}


bool Disc::parseCue(const std::string& cuePath) {
	std::ifstream cueFile(cuePath);
    if (!cueFile.is_open()) {
        std::cout << "CDROM: Could not open CUE sheet: " << cuePath << std::endl;
        return false;
    }

    tracks.clear();
    std::string line;
    Track currentTrack;
    bool inTrack = false;

    std::filesystem::path basePath = std::filesystem::path(cuePath).parent_path();
    std::string currentBinFilename;

    while (std::getline(cueFile, line)) {
        std::string trimmed = trim(line);
        if (trimmed.empty() || trimmed[0] == '#') continue;

        std::stringstream ss(trimmed);
        std::string command;
        ss >> command;

        if (command == "FILE") {
            // Extract the path inside quotes
            size_t firstQuote = trimmed.find('"');
            size_t lastQuote = trimmed.rfind('"');
            if (firstQuote != std::string::npos && lastQuote != std::string::npos && firstQuote != lastQuote) {
                currentBinFilename = trimmed.substr(firstQuote + 1, lastQuote - firstQuote - 1);
            } 
            else {
                ss >> currentBinFilename;
            }
        }
        else if (command == "TRACK") {
            if (inTrack) {
                tracks.push_back(currentTrack);
            }
            inTrack = true;
            currentTrack = Track();
            
            // Store the absolute path so readSector() can open it directly
            currentTrack.filename = (basePath / currentBinFilename).string();

            int trackNumber = 0;
            std::string typeString;
            ss >> trackNumber >> typeString;

            currentTrack.number = trackNumber;
            if (typeString == "MODE2/2352") {
                currentTrack.type = TrackType::Mode2_2352;
            } 
            else if (typeString == "AUDIO") {
                currentTrack.type = TrackType::Audio;
            } 
            else {
                currentTrack.type = TrackType::Unknown;
            }
        }
        else if (command == "INDEX") {
            int indexNumber = 0;
            std::string minuteSecondFrameString;
            ss >> indexNumber >> minuteSecondFrameString;

            // INDEX 01 designates the start of the actual track data.
            if ((indexNumber == 0 || indexNumber == 1) && inTrack) {
                int minutes = 0, seconds = 0, frames = 0;
                char colon1 = 0, colon2 = 0;
                std::stringstream minuteSecondFrameStream(minuteSecondFrameString);
                minuteSecondFrameStream >> minutes >> colon1 >> seconds >> colon2 >> frames;
                uint32_t parsedLogicalBlockAddress = minuteSecondFrameToLogicalBlockAddress(minutes, seconds, frames);

                if (indexNumber == 1) {
                    currentTrack.indexLogicalBlockAddress = parsedLogicalBlockAddress;
                    currentTrack.fileByteOffset = 0;
                }
                else {
                    currentTrack.index0LogicalBlockAddress = parsedLogicalBlockAddress;
                    currentTrack.hasIndex0 = true;
                }
            }
        }
    }

    if (inTrack) {
        tracks.push_back(currentTrack);
    }

    uint32_t globalLogicalBlockAddress = 0;
    uint32_t currentFileStartLogicalBlockAddress = 0;
    uint32_t currentFileCutSectors = 0;
    std::string lastFilename;
    TrackType previousTrackType = TrackType::Unknown;

    for (auto& track : tracks) {
        if (track.filename != lastFilename) {
            const std::string lastFilenameBeforeThisTrack = lastFilename;
            currentFileStartLogicalBlockAddress = globalLogicalBlockAddress;
            lastFilename = track.filename;

            std::error_code fileSizeError;
			uintmax_t fileSize = std::filesystem::file_size(track.filename, fileSizeError);
			if (fileSizeError) {
				std::cout << "CDROM: Could not find BIN file: " << track.filename << std::endl;
				tracks.clear();
				totalSectors = 0;
				return false;
			}
            // In a file AFTER the first, the first INDEX of its first track may sit after the start of the file (e.g. INDEX 01 00:02:00 with no INDEX 00).
            // Those leading sectors are cut: they are not on the disc timeline. Real hardware (cdlGetTD12/25/0 in the pcsx-redux tests) and pcsx-redux's cue parser agree on this.
            // The first file is never cut, so a single BIN keeps INDEX 01 == its sector (INDEX 01 00:02:00 means sector 150).
            /// @todo (accuracy): pcsx-redux's parser also cuts the first file; no hardware measurement covers that case, so it keeps the old behaviour.
            const uint32_t fileSectors = static_cast<uint32_t>(fileSize / 2352);
            const bool isFirstFile = lastFilenameBeforeThisTrack.empty();
            currentFileCutSectors = isFirstFile ? 0 : std::min(fileSectors, track.hasIndex0 ? track.index0LogicalBlockAddress : track.indexLogicalBlockAddress);
            globalLogicalBlockAddress += fileSectors - currentFileCutSectors;
        }
        track.fileStartLogicalBlockAddress = currentFileStartLogicalBlockAddress;
        track.fileCutSectors = currentFileCutSectors;
        const uint32_t index1Relative = track.indexLogicalBlockAddress > currentFileCutSectors ? track.indexLogicalBlockAddress - currentFileCutSectors : 0;
        const uint32_t index0Relative = track.index0LogicalBlockAddress > currentFileCutSectors ? track.index0LogicalBlockAddress - currentFileCutSectors : 0;

        // INDEX 01 is relative to the start of the track's file. In a single-BIN image that is the real track start,
        // in a multi-BIN image it is the pregap length when the file includes the pregap (usually 00:02:00 for audio).
        track.startLogicalBlockAddress = currentFileStartLogicalBlockAddress + index1Relative;

        // Where the track's pregap (index 00) begins. The drive reports sectors in here as THIS track, index 0.
        if (track.hasIndex0) {
            track.pregapStartLogicalBlockAddress = currentFileStartLogicalBlockAddress + index0Relative;
        }
        else if (track.type == TrackType::Audio && previousTrackType == TrackType::Mode2_2352 && index1Relative >= 150) {
            track.pregapStartLogicalBlockAddress = track.startLogicalBlockAddress - 150; // no INDEX 00 in the cue, but audio after data always has a 2 second pregap
        }
        else {
            track.pregapStartLogicalBlockAddress = track.startLogicalBlockAddress;
        }
        
        previousTrackType = track.type;
    }

    totalSectors = globalLogicalBlockAddress;

    cueFile.close();

    return true;
}


bool Disc::parseChd(const std::string& chdPath) {
	const chd_error openError = chd_open(chdPath.c_str(), CHD_OPEN_READ, nullptr, &chdFile);
	if (openError != CHDERR_NONE) {
		std::cout << "CDROM: Could not open CHD: " << chdPath << " (" << chd_error_string(openError) << ")" << std::endl;
		chdFile = nullptr;
		return false;
	}

	// A CD CHD stores one 2448-byte frame (2352 bytes of sector plus 96 of subchannel) per unit
	const chd_header* header = chd_get_header(chdFile);
	if (header->unitbytes != CD_FRAME_SIZE || header->hunkbytes % CD_FRAME_SIZE != 0) {
		std::cout << "CDROM: CHD is not a CD image: " << chdPath << std::endl;
		unload();
		return false;
	}

	chdFramesPerHunk = header->hunkbytes / CD_FRAME_SIZE;
	chdHunkBuffer.resize(header->hunkbytes);

	uint32_t nextLogicalBlockAddress = 0;
	uint32_t nextChdFrame = 0;

	for (uint32_t trackIndex = 0; ; ++trackIndex) {
		char metadataText[256] = {};
		if (chd_get_metadata(chdFile, CDROM_TRACK_METADATA2_TAG, trackIndex, metadataText, sizeof(metadataText) - 1, nullptr, nullptr, nullptr) != CHDERR_NONE) {
			break;
		}

		ChdTrackMetadata metadata;
		if (!parseChdTrackMetadata(metadataText, metadata)) {
			std::cout << "CDROM: Could not read the CHD's track metadata: " << metadataText << std::endl;
			unload();
			return false;
		}

		Track track;
		track.number = metadata.trackNumber;
		if (metadata.type == "AUDIO") {
			track.type = TrackType::Audio;
		}
		else if (metadata.type == "MODE2_RAW") {
			track.type = TrackType::Mode2_2352;
		}
		else {
			std::cout << "CDROM: CHD track " << metadata.trackNumber << " has an unsupported type: " << metadata.type << std::endl;
			unload();
			return false;
		}

		// The first track's pregap lies before sector 0 on the disc timeline, so a virtual one takes no sectors there
		const bool isFirstTrack = tracks.empty();
		const uint32_t pregap = static_cast<uint32_t>(metadata.pregap);
		const uint32_t pregapSectors = (metadata.pregapIsStored || !isFirstTrack) ? pregap : 0;
		track.virtualPregapSectors = metadata.pregapIsStored ? 0 : pregapSectors;

		track.pregapStartLogicalBlockAddress = nextLogicalBlockAddress;
		track.startLogicalBlockAddress = nextLogicalBlockAddress + pregapSectors;
		track.chdFrameOffset = nextChdFrame;
		tracks.push_back(track);

		const uint32_t frames = static_cast<uint32_t>(metadata.frames);
		nextLogicalBlockAddress += track.virtualPregapSectors + frames;
		nextChdFrame += frames + (CD_TRACK_PADDING - frames % CD_TRACK_PADDING) % CD_TRACK_PADDING;
	}

	if (tracks.empty()) {
		std::cout << "CDROM: CHD has no CD track metadata: " << chdPath << std::endl;
		unload();
		return false;
	}

	totalSectors = nextLogicalBlockAddress;
	format = Format::Chd;
	return true;
}


bool Disc::readSector(uint32_t logicalBlockAddress, uint8_t* destination2352) {
	if (format == Format::Chd) {
		return readSectorFromChd(logicalBlockAddress, destination2352);
	}

	return readSectorFromBin(logicalBlockAddress, destination2352);
}


bool Disc::readSectorFromBin(uint32_t logicalBlockAddress, uint8_t* destination2352) {
	const Track* targetTrack = nullptr;

	// Find which track contains this Logical Block Address
	for (size_t i = 0; i < tracks.size(); ++i) {
		if (logicalBlockAddress >= tracks[i].fileStartLogicalBlockAddress) {
			targetTrack = &tracks[i];
		}
		else {
			break;
		}
	}

	if (!targetTrack) {
		std::cerr << "CDROM: Logical Block Address " << logicalBlockAddress << " is out of bounds." << std::endl;
		return false;
	}

	std::ifstream trackFile(targetTrack->filename, std::ios::binary);
	if (!trackFile.is_open()) {
		std::cerr << "CDROM: Could not open track file: " << targetTrack->filename << std::endl;
		return false;
	}

	// Calculate offset relative to the start of THIS file
	uint32_t logicalBlockAddressOffsetWithinFile = logicalBlockAddress - targetTrack->fileStartLogicalBlockAddress;
	uint64_t byteOffset = (static_cast<uint64_t>(logicalBlockAddressOffsetWithinFile) + targetTrack->fileCutSectors) * 2352; // 64-bit before adding the cut: a huge sector number must not wrap into the file

	trackFile.seekg(byteOffset, std::ios::beg);
	trackFile.read(reinterpret_cast<char*>(destination2352), 2352);

	return trackFile.gcount() == 2352;
}


bool Disc::readSectorFromChd(uint32_t logicalBlockAddress, uint8_t* destination2352) {
	if (logicalBlockAddress >= totalSectors) {
		return false;
	}

	// The track whose range holds this sector: the last one that starts at or before it
	const Track* targetTrack = &tracks.front();
	for (const Track& track : tracks) {
		if (logicalBlockAddress < track.pregapStartLogicalBlockAddress) {
			break;
		}
		targetTrack = &track;
	}

	const uint32_t sectorWithinTrack = logicalBlockAddress - targetTrack->pregapStartLogicalBlockAddress;
	if (sectorWithinTrack < targetTrack->virtualPregapSectors) {
		std::memset(destination2352, 0, CD_MAX_SECTOR_DATA);
		return true;
	}

	const uint32_t frame = targetTrack->chdFrameOffset + (sectorWithinTrack - targetTrack->virtualPregapSectors);
	const uint32_t hunk = frame / chdFramesPerHunk;

	if (hunk != chdCachedHunk) {
		const chd_error readError = chd_read(chdFile, hunk, chdHunkBuffer.data());
		if (readError != CHDERR_NONE) {
			chdCachedHunk = UINT32_MAX;
			std::cerr << "CDROM: Could not read CHD hunk " << hunk << ": " << chd_error_string(readError) << std::endl;
			return false;
		}
		chdCachedHunk = hunk;
	}

	const uint8_t* frameBytes = chdHunkBuffer.data() + static_cast<size_t>(frame % chdFramesPerHunk) * CD_FRAME_SIZE;
	std::memcpy(destination2352, frameBytes, CD_MAX_SECTOR_DATA);

	// A CHD stores CD audio samples big-endian, the drive hands them out little-endian
	if (targetTrack->type == TrackType::Audio) {
		for (size_t byteIndex = 0; byteIndex < CD_MAX_SECTOR_DATA; byteIndex += 2) {
			std::swap(destination2352[byteIndex], destination2352[byteIndex + 1]);
		}
	}

	return true;
}


const Disc::Track* Disc::getTrack(int trackNumber) const {
    for (const auto& track : tracks) {
        if (track.number == trackNumber) return &track;
    }
    return nullptr;
}


//Privates
std::string Disc::trim(const std::string& stringToTrim) {
    size_t first = stringToTrim.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    size_t last = stringToTrim.find_last_not_of(" \t\r\n");
    return stringToTrim.substr(first, (last - first + 1));
}


void Disc::printInsertedDisc() {
	uint8_t sector[2352];
	if (!readSector(16, sector)) {
		std::cout << "CDROM: Loaded disc with " << tracks.size() << " tracks." << std::endl;
		return;
	}

	// Mode 2 Form 1 sector: data starts at byte 24. The Volume Identifier is a 32-byte string at offset 40 of the data payload (24 + 40 = 64).
	char volumeIdentifier[33] = {0};
	std::memcpy(volumeIdentifier, &sector[64], 32);

	std::string gameName = trim(volumeIdentifier);
	if (gameName.empty()) {
		gameName = "Unknown Title";
	}

	std::cout << "CDROM: Inserted Disc - " << gameName << " (" << tracks.size() << " tracks)" << std::endl;
}


void Disc::unload() {
	if (chdFile) {
		chd_close(chdFile);
		chdFile = nullptr;
	}

	chdHunkBuffer.clear();
	chdCachedHunk = UINT32_MAX;
	tracks.clear();
	totalSectors = 0;
	format = Format::CueBin;
}

