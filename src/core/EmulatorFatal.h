#pragma once

#include <ios>
#include <sstream>
#include <stdexcept>
#include <string>

// Which part of the emulator hit the error
enum class FatalCategory { Cpu, Gte, Bus, Dma, Gpu, Mdec };

// "CPU", "BUS" and so on, as shown on screen and in the console
const char* fatalCategoryName(FatalCategory category);

// Thrown when the emulator hits something it cannot continue from.
// what() is the full text with the tag ("BUS: Unhandled read16 at address: 0x1F801130").
class EmulatorFatalError : public std::runtime_error {
public:
	EmulatorFatalError(FatalCategory category, const std::string& detail);

	FatalCategory category() const { return m_category; }
	const std::string& detail() const { return m_detail; } // the message without the tag

private:
	FatalCategory m_category;
	std::string m_detail;
};

// Builds a message the way std::cout does, so the existing "<< std::hex << address" code moves over unchanged
class FatalMessage {
public:
	template <typename Value>
	FatalMessage& operator<<(const Value& value) {
		m_stream << value;
		return *this;
	}

	FatalMessage& operator<<(std::ios_base& (*manipulator)(std::ios_base&)) {
		m_stream << manipulator;
		return *this;
	}

	std::string text() const { return m_stream.str(); }

private:
	std::ostringstream m_stream;
};

// Reports an error the emulator cannot continue from. The message is the text only, without "FATAL:" or the tag.
// By default it prints and exits with code 1, as before (so the test suite is unaffected).
// With setEmulatorFatalThrows(true) it throws EmulatorFatalError instead, for the dashboard to catch.
[[noreturn]] void emulatorFatal(FatalCategory category, const std::string& message);
[[noreturn]] void emulatorFatal(FatalCategory category, const FatalMessage& message);
void setEmulatorFatalThrows(bool shouldThrow);