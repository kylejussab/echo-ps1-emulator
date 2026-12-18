#!/usr/bin/env python3
"""Builds the disc image that pcsx-redux's CD-ROM unit test (nugget/tests/cdrom/cdrom.ps-exe) expects.

This is a port of nugget/tests/cdrom/create-test-iso.lua, which only runs inside PCSX-Redux. The layout is the same:
	- track 1: a 70 minute Mode 2 data track (LBA 0 to 314999), every sector stamped with its LBA in its first 3 bytes,
	  with a minimal ISO9660 skeleton at LBA 16 to 18 and a boot file from LBA 19
	- an XA-ADPCM region at LBA 135000 to 179999 (streams of sine tones in every coding the drive supports)
	- tracks 2 to 25: CD-DA tracks holding a 450 Hz tone, with the INDEX 00 pregaps the tests look for

Differences from the original, none of which the tests are expected to notice:
	- EDC/ECC are left zero in Form 1 sectors (the original computes them).
	- The boot file is a small placeholder PS-EXE unless --boot-exe is given (the original uses monitor-retail.ps-exe).
	- Disc licence sectors are zero (the original does the same when no disc is mounted).

Only the Python standard library is used. Output: test.cue, test.bin and test-t2.bin ... test-t25.bin (about 760 MB).
"""

import argparse
import math
import os
import struct
import sys
import time

RAW_SECTOR_SIZE = 2352
FORM_1_DATA_SIZE = 2048
MODE_2_RAW_DATA_SIZE = 2336
SECTORS_PER_SECOND = 75
SECTORS_PER_MINUTE = 60 * SECTORS_PER_SECOND
LEAD_IN_SECTORS = 150
SYNC_PATTERN = bytes([0x00] + [0xFF] * 10 + [0x00])
FORM_1_SUBHEADER = bytes([0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x08, 0x00])
DATA_TRACK_SECTOR_COUNT = 70 * SECTORS_PER_MINUTE
XA_START = 30 * SECTORS_PER_MINUTE
XA_END = 40 * SECTORS_PER_MINUTE
COMPLETION_MARKER_NAME = "generated.ok"


def to_binary_coded_decimal(value):
	return ((value // 10) << 4) | (value % 10)


def sector_header(logical_block_address):
	total_frames = logical_block_address + LEAD_IN_SECTORS
	minutes = total_frames // SECTORS_PER_MINUTE
	seconds = (total_frames // SECTORS_PER_SECOND) % 60
	frames = total_frames % SECTORS_PER_SECOND
	return SYNC_PATTERN + bytes([to_binary_coded_decimal(minutes), to_binary_coded_decimal(seconds), to_binary_coded_decimal(frames), 0x02])


class SectorWriter:
	"""Appends Mode 2 sectors to the data track file, one logical block address after the other."""

	def __init__(self, file_handle):
		self.file_handle = file_handle
		self.next_logical_block_address = 0
		self.pending_sectors = []

	def write_form_1(self, data):
		sector = bytearray(RAW_SECTOR_SIZE)
		sector[0:16] = sector_header(self.next_logical_block_address)
		sector[16:24] = FORM_1_SUBHEADER
		sector[24:24 + len(data)] = data
		self._append(bytes(sector))

	def write_mode_2_raw(self, data):
		self._append(sector_header(self.next_logical_block_address) + bytes(data))

	def write_stamped_form_1_sectors(self, first_logical_block_address, end_logical_block_address):
		"""Writes Form 1 sectors whose data is zeros except for the LBA stamped in the first 3 bytes."""
		assert first_logical_block_address == self.next_logical_block_address
		sector = bytearray(RAW_SECTOR_SIZE)
		sector[16:24] = FORM_1_SUBHEADER
		for logical_block_address in range(first_logical_block_address, end_logical_block_address):
			sector[0:16] = sector_header(logical_block_address)
			sector[24] = logical_block_address & 0xFF
			sector[25] = (logical_block_address >> 8) & 0xFF
			sector[26] = (logical_block_address >> 16) & 0xFF
			self._append(bytes(sector))

	def _append(self, sector):
		assert len(sector) == RAW_SECTOR_SIZE
		self.pending_sectors.append(sector)
		self.next_logical_block_address += 1
		if len(self.pending_sectors) >= 2048:
			self.flush()

	def flush(self):
		self.file_handle.write(b"".join(self.pending_sectors))
		self.pending_sectors = []


# Port of PCSX::ADPCM::Encoder (src/supportpsx/adpcm.cc) in its XA mode, the only mode this disc needs.
FILTER_COEFFICIENTS = ((0.0, 0.0), (-0.9375, 0.0), (-1.796875, 0.8125), (-1.53125, 0.859375), (-1.90625, 0.9375))


class XaAdpcmEncoder:
	def __init__(self):
		self.last_block_samples = [[0.0, 0.0], [0.0, 0.0]]
		self.anomalies = [[0.0, 0.0], [0.0, 0.0]]
		self.factors = [1.0] * 10
		self.factors[4] = 1000.0

	def _find_filter_and_shift(self, converted, channel):
		minimum_maximum = 1.8e+307
		best_filter = 0
		filtered_maximums = [0.0] * 5
		all_filtered = [None] * 5
		anomalies = self.anomalies[channel]
		last_samples = self.last_block_samples[channel]
		for filter_index in range(5):
			sample_one = last_samples[0]
			sample_two = last_samples[1]
			coefficient_one, coefficient_two = FILTER_COEFFICIENTS[filter_index]
			carry_one = anomalies[0] * coefficient_one + anomalies[1] * coefficient_two
			carry_two = anomalies[0] * coefficient_two
			filtered = []
			maximum = 0.0
			for index in range(28):
				next_value = converted[index]
				value = sample_one * coefficient_one + sample_two * coefficient_two + next_value
				filtered.append(value)
				if index == 0:
					value += carry_one
				elif index == 1:
					value += carry_two
				if value <= 0.0:
					value = -value
				if maximum < value:
					maximum = value
				sample_two = sample_one
				sample_one = next_value
			filtered_maximums[filter_index] = maximum
			all_filtered[filter_index] = filtered
			factorized = self.factors[filter_index] * maximum
			if factorized < minimum_maximum:
				best_filter = filter_index
				minimum_maximum = factorized
			if filter_index == 0 and maximum <= 7.0:
				break
		last_samples[0] = sample_one
		last_samples[1] = sample_two
		maximum_integer = int(filtered_maximums[best_filter] * self.factors[best_filter + 5])
		maximum_integer = max(-32768, min(32767, maximum_integer))
		mask = 0x4000
		shift = 12
		for candidate_shift in range(12):
			if mask & (maximum_integer + (mask >> 3)):
				shift = candidate_shift
				break
			mask >>= 1
		return all_filtered[best_filter], best_filter, shift

	def _convert(self, filtered, filter_index, shift, channel, eight_bit):
		multiplier = float(1 << shift)
		anomalies = self.anomalies[channel]
		coefficient_one, coefficient_two = FILTER_COEFFICIENTS[filter_index]
		encoded = []
		for index in range(28):
			sample = anomalies[0] * coefficient_one + anomalies[1] * coefficient_two + filtered[index]
			sample_integer = int(sample * multiplier)
			if eight_bit:
				sample_integer = (sample_integer + 128) & -256
			else:
				sample_integer = (sample_integer + 2048) & -4096
			sample_integer = max(-32768, min(32767, sample_integer))
			encoded.append(sample_integer)
			anomalies[1] = anomalies[0]
			anomalies[0] = float(sample_integer >> shift) - sample
		return encoded

	def _process_block(self, samples, start, channels, eight_bit):
		"""Encodes 28 frames. Returns the encoded samples, filter and shift of each channel."""
		encoded_channels = []
		filters = []
		shifts = []
		for channel in range(channels):
			converted = [max(-30720.0, min(30719.0, float(samples[start + index * channels + channel]))) for index in range(28)]
			filtered, filter_index, shift = self._find_filter_and_shift(converted, channel)
			encoded_channels.append(self._convert(filtered, filter_index, shift, channel, eight_bit))
			filters.append(filter_index)
			shifts.append(shift)
		return encoded_channels, filters, shifts

	def process_xa_block(self, samples, start, channels, eight_bit):
		"""Encodes one 128 byte XA sound group from 224 (4-bit) or 112 (8-bit) 16-bit values."""
		output = bytearray(128)
		units = []
		if channels == 1:
			unit_count = 4 if eight_bit else 8
			for unit in range(unit_count):
				encoded_channels, filters, shifts = self._process_block(samples, start + unit * 28, 1, eight_bit)
				header = (shifts[0] & 0x0F) | ((filters[0] & 0x0F) << 4)
				if eight_bit:
					for copy in range(4):
						output[unit + copy * 4] = header
				else:
					offset = (unit & 3) + (unit >> 2) * 8
					output[offset] = header
					output[offset + 4] = header
				units.append(encoded_channels[0])
		else:
			block_count = 2 if eight_bit else 4
			for block in range(block_count):
				encoded_channels, filters, shifts = self._process_block(samples, start + block * 56, 2, eight_bit)
				left_header = (shifts[0] & 0x0F) | ((filters[0] & 0x0F) << 4)
				right_header = (shifts[1] & 0x0F) | ((filters[1] & 0x0F) << 4)
				if eight_bit:
					for copy in range(4):
						output[block * 2 + copy * 4] = left_header
						output[block * 2 + copy * 4 + 1] = right_header
				else:
					offset = (block & 1) + (block >> 1) * 4
					output[offset * 2 + 0] = left_header
					output[offset * 2 + 1] = right_header
					output[offset * 2 + 4] = left_header
					output[offset * 2 + 5] = right_header
				units.append(encoded_channels[0])
				units.append(encoded_channels[1])
		for sample_index in range(28):
			for byte_index in range(4):
				if eight_bit:
					output[16 + sample_index * 4 + byte_index] = (units[byte_index][sample_index] >> 8) & 0xFF
				else:
					low_nibble = (units[byte_index * 2][sample_index] >> 12) & 0x0F
					high_nibble = (units[byte_index * 2 + 1][sample_index] >> 12) & 0x0F
					output[16 + sample_index * 4 + byte_index] = low_nibble | (high_nibble << 4)
		return output


def tone_sample(frequency, sample_rate, time_index):
	return math.sin(2 * math.pi * frequency * time_index / sample_rate)


class XaStream:
	def __init__(self, file_number, channel, coding, left_frequency, right_frequency=None):
		self.file_number = file_number
		self.channel = channel
		self.coding = coding
		self.stereo = (coding & 0x01) != 0
		self.sample_rate = 18900 if (coding & 0x04) != 0 else 37800
		self.eight_bit = (coding & 0x10) != 0
		self.left_frequency = left_frequency
		self.right_frequency = left_frequency if right_frequency is None else right_frequency
		self.time_index = 0
		self.encoder = XaAdpcmEncoder()


class XaPlan:
	"""Which sectors of the XA region carry which stream, exactly as laid out in create-test-iso.lua."""

	def __init__(self):
		self.entries = {}
		self._build()

	def _place(self, logical_block_address, entry):
		if logical_block_address < XA_START or logical_block_address >= XA_END:
			raise ValueError("XA plan outside its region: %d" % logical_block_address)
		if logical_block_address in self.entries:
			raise ValueError("XA plan collision at %d" % logical_block_address)
		self.entries[logical_block_address] = entry

	def _place_stream(self, stream, first_logical_block_address, stride, count, submode=None, overrides=None):
		for index in range(count):
			stream_submode = 0x64 if submode is None else submode
			if overrides is not None:
				if index in overrides:
					stream_submode |= overrides[index]
			elif index == count - 1:
				stream_submode |= 0x81
			self._place(first_logical_block_address + index * stride, ("audio", stream, stream_submode))
		return first_logical_block_address + count * stride

	def _build(self):
		logical_block_address = XA_START
		gap = 16
		groups = 200
		for channel in range(8):
			self._place_stream(XaStream(1, channel, 0x00, 300 + 100 * channel), logical_block_address + channel, 16, groups)
		logical_block_address += 16 * groups + gap
		self._place_stream(XaStream(1, 0, 0x00, 1000), logical_block_address, 16, groups)
		self._place_stream(XaStream(2, 0, 0x00, 1500), logical_block_address + 8, 16, groups)
		logical_block_address += 16 * groups + gap
		formats = (
			(8, 0x01, 8, 200, (440, 660)),
			(9, 0x04, 32, 100, (500,)),
			(10, 0x05, 16, 100, (440, 660)),
			(11, 0x10, 8, 200, (700,)),
			(12, 0x11, 4, 200, (440, 660)),
			(13, 0x14, 16, 100, (800,)),
			(14, 0x15, 8, 100, (440, 660)),
		)
		for channel, coding, stride, count, frequencies in formats:
			stream = XaStream(1, channel, coding, frequencies[0], frequencies[1] if len(frequencies) > 1 else None)
			logical_block_address = self._place_stream(stream, logical_block_address, stride, count) + gap
		self._place_stream(XaStream(1, 0, 0x00, 1200), logical_block_address, 16, groups)
		self._place_stream(XaStream(1, 1, 0x00, 1300), logical_block_address + 8, 16, groups, 0x24)
		self._place_stream(XaStream(1, 0xFF, 0x00, 1400), logical_block_address + 12, 16, groups)
		for index in range(groups):
			self._place(logical_block_address + 4 + index * 16, ("form2data",))
		logical_block_address += 16 * groups + gap
		self._place_stream(XaStream(1, 3, 0x00, 900), logical_block_address, 16, 50, None, {24: 0x80, 34: 0x01, 49: 0x81})


def build_audio_sector(stream, submode, logical_block_address):
	sector = bytearray(MODE_2_RAW_DATA_SIZE)
	sector[0:8] = bytes([stream.file_number, stream.channel, submode, stream.coding]) * 2
	values_per_block = 112 if stream.eight_bit else 224
	frames = values_per_block // 2 if stream.stereo else values_per_block
	samples = []
	for _ in range(18 * frames):
		if stream.stereo:
			samples.append(int(25000 * tone_sample(stream.left_frequency, stream.sample_rate, stream.time_index)))
			samples.append(int(25000 * tone_sample(stream.right_frequency, stream.sample_rate, stream.time_index)))
		else:
			samples.append(int(25000 * tone_sample(stream.left_frequency, stream.sample_rate, stream.time_index)))
		stream.time_index += 1
	for block in range(18):
		sector[8 + 128 * block:8 + 128 * (block + 1)] = stream.encoder.process_xa_block(samples, values_per_block * block, 2 if stream.stereo else 1, stream.eight_bit)
	stamp_offset = 8 + 0x900
	sector[stamp_offset:stamp_offset + 4] = bytes([logical_block_address & 0xFF, (logical_block_address >> 8) & 0xFF, (logical_block_address >> 16) & 0xFF, ord("X")])
	return sector


def build_form_2_data_sector(logical_block_address):
	sector = bytearray(MODE_2_RAW_DATA_SIZE)
	sector[0:8] = bytes([1, 0, 0x28, 0]) * 2
	sector[8:12] = bytes([logical_block_address & 0xFF, (logical_block_address >> 8) & 0xFF, (logical_block_address >> 16) & 0xFF, ord("D")])
	return sector


def build_placeholder_boot_file():
	"""A header-only PS-EXE followed by one sector of NOPs. Real content is not needed by the tests."""
	header = bytearray(FORM_1_DATA_SIZE)
	header[0:8] = b"PS-X EXE"
	struct.pack_into("<IIII", header, 0x10, 0x80010000, 0, 0x80010000, FORM_1_DATA_SIZE)
	struct.pack_into("<I", header, 0x30, 0x801FFF00)
	return bytes(header) + bytes(FORM_1_DATA_SIZE)


def write_data_track(path, boot_file_data):
	started = time.time()
	with open(path, "wb") as data_track:
		writer = SectorWriter(data_track)

		# Licence area, LBA 0 to 15: Form 1 sectors with zero data.
		for _ in range(16):
			writer.write_form_1(bytes(FORM_1_DATA_SIZE))

		primary_volume_descriptor = bytearray(FORM_1_DATA_SIZE)
		primary_volume_descriptor[0] = 1
		primary_volume_descriptor[1:6] = b"CD001"
		primary_volume_descriptor[6] = 1
		struct.pack_into("<I", primary_volume_descriptor, 132, 1)
		struct.pack_into("<I", primary_volume_descriptor, 140, 17)
		primary_volume_descriptor[156] = 34
		struct.pack_into("<I", primary_volume_descriptor, 158, 18)
		struct.pack_into("<I", primary_volume_descriptor, 166, 2048)
		primary_volume_descriptor[181] = 2
		primary_volume_descriptor[188] = 1

		path_table = bytearray(FORM_1_DATA_SIZE)
		path_table[0] = 1
		path_table[2] = 18
		path_table[6] = 1

		root_directory = bytearray(FORM_1_DATA_SIZE)
		root_directory[0] = 42
		struct.pack_into("<I", root_directory, 2, 19)
		struct.pack_into("<I", root_directory, 10, len(boot_file_data))
		root_directory[32] = 9
		root_directory[33:42] = b"PSX.EXE;1"

		writer.write_form_1(primary_volume_descriptor)
		writer.write_form_1(path_table)
		writer.write_form_1(root_directory)

		for offset in range(0, len(boot_file_data), FORM_1_DATA_SIZE):
			writer.write_form_1(boot_file_data[offset:offset + FORM_1_DATA_SIZE])

		writer.write_stamped_form_1_sectors(writer.next_logical_block_address, XA_START)

		plan = XaPlan()
		for logical_block_address in range(XA_START, XA_END):
			entry = plan.entries.get(logical_block_address)
			if entry is None:
				writer.write_stamped_form_1_sectors(logical_block_address, logical_block_address + 1)
			elif entry[0] == "audio":
				writer.write_mode_2_raw(build_audio_sector(entry[1], entry[2], logical_block_address))
			else:
				writer.write_mode_2_raw(build_form_2_data_sector(logical_block_address))

		writer.write_stamped_form_1_sectors(XA_END, DATA_TRACK_SECTOR_COUNT)
		writer.flush()
		assert writer.next_logical_block_address == DATA_TRACK_SECTOR_COUNT
	print("  data track: %d sectors in %.0f s" % (DATA_TRACK_SECTOR_COUNT, time.time() - started))


def build_audio_sector_bytes():
	sector = bytearray(RAW_SECTOR_SIZE)
	for index in range(588):
		value = round(25000 * tone_sample(450, 44100, index))
		low_byte = value & 0xFF
		high_byte = (value >> 8) & 0xFF
		sector[index * 4:index * 4 + 4] = bytes([low_byte, high_byte, low_byte, high_byte])
	return bytes(sector)


def write_audio_track(path, sector_count):
	sector = build_audio_sector_bytes()
	with open(path, "wb") as audio_track:
		for _ in range(sector_count):
			audio_track.write(sector)


def build_cue_sheet():
	lines = [
		'FILE "test.bin" BINARY',
		"  TRACK 01 MODE2/2352",
		"    INDEX 01 00:00:00",
		'FILE "test-t2.bin" BINARY',
		"  TRACK 02 AUDIO",
		"    INDEX 01 00:00:00",
		'FILE "test-t3.bin" BINARY',
		"  TRACK 03 AUDIO",
		"    INDEX 01 00:00:00",
		'FILE "test-t4.bin" BINARY',
		"  TRACK 04 AUDIO",
		"    INDEX 00 00:00:00",
		"    INDEX 01 00:02:00",
		'FILE "test-t5.bin" BINARY',
		"  TRACK 05 AUDIO",
		"    INDEX 00 00:00:00",
		"    INDEX 01 00:02:45",
		'FILE "test-t6.bin" BINARY',
		"  TRACK 06 AUDIO",
		"    INDEX 00 00:00:00",
		"    INDEX 01 00:02:00",
	]
	for track in range(7, 26):
		lines += ['FILE "test-t%d.bin" BINARY' % track, "  TRACK %02d AUDIO" % track, "    INDEX 01 00:02:00"]
	return "\n".join(lines) + "\n"


def generate(output_directory, boot_file_data):
	os.makedirs(output_directory, exist_ok=True)
	marker_path = os.path.join(output_directory, COMPLETION_MARKER_NAME)
	if os.path.exists(marker_path):
		os.remove(marker_path)
	write_data_track(os.path.join(output_directory, "test.bin"), boot_file_data)
	write_audio_track(os.path.join(output_directory, "test-t2.bin"), SECTORS_PER_SECOND * 5)
	for track in range(3, 26):
		write_audio_track(os.path.join(output_directory, "test-t%d.bin" % track), SECTORS_PER_SECOND * 5 + 15)
	with open(os.path.join(output_directory, "test.cue"), "w", newline="\n") as cue_file:
		cue_file.write(build_cue_sheet())
	with open(marker_path, "w") as marker_file:
		marker_file.write("complete\n")


def main():
	default_output_directory = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "generated", "cdrom-test-disc")
	parser = argparse.ArgumentParser(description="Build the disc image the pcsx-redux CD-ROM test expects.")
	parser.add_argument("--output-directory", default=default_output_directory, help="where test.cue and the .bin files are written")
	parser.add_argument("--boot-exe", help="PS-EXE to place on the data track as PSX.EXE (default: a small placeholder)")
	parser.add_argument("--force", action="store_true", help="regenerate even if a complete disc already exists")
	options = parser.parse_args()

	output_directory = os.path.normpath(options.output_directory)
	if not options.force and os.path.exists(os.path.join(output_directory, COMPLETION_MARKER_NAME)):
		print("CD-ROM test disc already generated: " + os.path.join(output_directory, "test.cue"))
		return 0

	if options.boot_exe:
		with open(options.boot_exe, "rb") as boot_file:
			boot_file_data = boot_file.read()
	else:
		boot_file_data = build_placeholder_boot_file()

	print("Generating the CD-ROM test disc in " + output_directory)
	started = time.time()
	generate(output_directory, boot_file_data)
	print("Done in %.0f s: %s" % (time.time() - started, os.path.join(output_directory, "test.cue")))
	return 0


if __name__ == "__main__":
	sys.exit(main())
