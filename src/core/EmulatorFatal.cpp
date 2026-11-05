#include "core/EmulatorFatal.h"
#include <cstdlib>
#include <iostream>

namespace {
	bool throwsOnFatal = false;
}

const char* fatalCategoryName(FatalCategory category) {
	switch (category) {
	case FatalCategory::Cpu:  return "CPU";
	case FatalCategory::Gte:  return "GTE";
	case FatalCategory::Bus:  return "BUS";
	case FatalCategory::Dma:  return "DMA";
	case FatalCategory::Gpu:  return "GPU";
	case FatalCategory::Mdec: return "MDEC";
	}
	return "EMULATOR";
}

EmulatorFatalError::EmulatorFatalError(FatalCategory category, const std::string& detail)
	: std::runtime_error(std::string(fatalCategoryName(category)) + ": " + detail),
	  m_category(category),
	  m_detail(detail) {}

void setEmulatorFatalThrows(bool shouldThrow) {
	throwsOnFatal = shouldThrow;
}

[[noreturn]] void emulatorFatal(FatalCategory category, const std::string& message) {
	const EmulatorFatalError error(category, message);
	if (throwsOnFatal) throw error;

	std::cout << "FATAL: " << error.what() << std::endl;
	std::exit(1);
}

[[noreturn]] void emulatorFatal(FatalCategory category, const FatalMessage& message) {
	emulatorFatal(category, message.text());
}