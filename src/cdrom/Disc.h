#pragma once

#include <cstdint>
#include <fstream>
#include <libchdr/chd.h>
#include <string>
#include <vector>


/// @brief Represents the optical media inserted into the CD-ROM drive, handling CUE sheet parsing, track layout management, and raw sector data retrieval.
class Disc {
public:
    /// @brief Defines the type of data contained within a specific track on the disc.
    enum class TrackType {
        Mode2_2352,
        Audio,
        Unknown
    };


    /// @brief Represents a single track on the disc, including its timing and file information.
    struct Track {
        int number = 0;
        TrackType type = TrackType::Unknown;
        uint32_t startLogicalBlockAddress = 0;      // Logical Block Address of INDEX 01 (where the track's audio/data really starts)
        uint32_t fileStartLogicalBlockAddress = 0;  // Logical Block Address of the first sector of the file this track lives in
        uint32_t indexLogicalBlockAddress = 0;      // INDEX 01 as written in the CUE: relative to the start of the file
        uint32_t index0LogicalBlockAddress = 0;      // INDEX 00 as written in the CUE: relative to the start of the file
        uint32_t fileByteOffset = 0;
        uint32_t fileCutSectors = 0;                 // leading sectors of the file that are NOT on the disc (see loadCue)
        std::string filename;
        bool hasIndex0 = false;
        uint32_t pregapStartLogicalBlockAddress = 0; // first sector of this track's pregap (== startLogicalBlockAddress when there is none)
        uint32_t chdFrameOffset = 0;                 // CHD only: index of the first frame of this track inside the CHD (the CHD pads every track to a multiple of 4 frames)
        uint32_t virtualPregapSectors = 0;           // CHD only: pregap sectors at the start of the track that are not stored in the CHD and read as zeros
    };

    Disc() = default;
	~Disc();
	Disc(const Disc&) = delete;
	Disc& operator=(const Disc&) = delete;

    
    /// @brief Loads a disc image and builds its track layout. A path ending in .chd is read as a CHD, anything else as a CUE sheet.
	/// @param path The file system path to the disc image.
	/// @param announce Whether to print the disc's title and track count once it is loaded.
	/// @return True if the disc was loaded and parsed successfully, false otherwise.
	bool load(const std::string& path, bool announce = true);


    /// @brief Reads a raw 2352-byte sector from the disc into the provided destination buffer.
    /// @param logicalBlockAddress The Logical Block Address of the sector to read.
    /// @param destination2352 Pointer to the buffer where the 2352 bytes will be written.
    /// @return True if the sector was read successfully, false otherwise.
    bool readSector(uint32_t logicalBlockAddress, uint8_t* destination2352);


    /// @brief Retrieves a pointer to a specific track by its track number.
    /// @param trackNumber The number of the track to retrieve.
    /// @return A constant pointer to the Track structure, or nullptr if the track does not exist.
    const Track* getTrack(int trackNumber) const;
    

    /// @brief Checks if a disc (CUE sheet) has been successfully loaded.
    /// @return True if at least one track is loaded, false otherwise.
    bool isLoaded() const { return !tracks.empty(); }


    /// @brief Retrieves the total number of tracks currently loaded on the disc.
    /// @return The total track count.
    uint32_t getTrackCount() const { return static_cast<uint32_t>(tracks.size()); }
    

    /// @brief Retrieves the total number of sectors on the disc.
    /// @return The total sector count.
    uint32_t getTotalSectors() const { return totalSectors; }

private:
    std::vector<Track> tracks;
    uint32_t totalSectors = 0;

    /// @brief Which kind of image the loaded disc came from, which decides how its sectors are read.
	enum class Format {
		CueBin,
		Chd
	};

	Format format = Format::CueBin;
	chd_file* chdFile = nullptr;
	std::vector<uint8_t> chdHunkBuffer; // the most recently decompressed hunk: a sector read decompresses a whole hunk, and reads are mostly sequential
	uint32_t chdCachedHunk = UINT32_MAX; // which hunk chdHunkBuffer holds, UINT32_MAX = none
	uint32_t chdFramesPerHunk = 0;


    /// @brief Parses a CUE sheet and its BIN files into the track table.
	/// @param cuePath The file system path to the .cue file.
	/// @return True if the CUE sheet and every BIN it references were found and parsed.
	bool parseCue(const std::string& cuePath);


	/// @brief Parses a CHD image's track metadata into the track table.
	/// @param chdPath The file system path to the .chd file.
	/// @return True if the CHD is a CD image with only track types the drive can read.
	bool parseChd(const std::string& chdPath);


	/// @brief Reads a raw 2352-byte sector from a BIN file.
	/// @param logicalBlockAddress The Logical Block Address of the sector to read.
	/// @param destination2352 Pointer to the buffer where the 2352 bytes will be written.
	/// @return True if the full sector was read.
	bool readSectorFromBin(uint32_t logicalBlockAddress, uint8_t* destination2352);


	/// @brief Reads a raw 2352-byte sector out of the CHD.
	/// @param logicalBlockAddress The Logical Block Address of the sector to read.
	/// @param destination2352 Pointer to the buffer where the 2352 bytes will be written.
	/// @return True if the sector was read.
	bool readSectorFromChd(uint32_t logicalBlockAddress, uint8_t* destination2352);


	/// @brief Forgets the loaded disc: closes the CHD if one is open and empties the track table.
	void unload();


	/// @brief Prints the inserted disc's title (from the ISO 9660 volume identifier) and track count.
	void printInsertedDisc();


    /// @brief Converts a Minute/Second/Frame timestamp into a Logical Block Address.
    /// @param minutes The minute component of the timestamp.
    /// @param seconds The second component of the timestamp.
    /// @param frames The frame component of the timestamp.
    /// @return The calculated Logical Block Address.
    static uint32_t minuteSecondFrameToLogicalBlockAddress(int minutes, int seconds, int frames) { return (minutes * 60 + seconds) * 75 + frames; };


    /// @brief Removes leading and trailing whitespace from a given string.
    /// @param stringToTrim The string to be trimmed.
    /// @return A new string with whitespace removed from both ends.
    static std::string trim(const std::string& stringToTrim);
};
