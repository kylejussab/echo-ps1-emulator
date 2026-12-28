#include <iostream>
#include "app/App.h"

int main() {
	App app;

	if (!app.initialize()) {
		std::cout << "FATAL: Failed to initialize Echo!" << std::endl;
		return 1;
	}

	app.run();

	return 0;
}
