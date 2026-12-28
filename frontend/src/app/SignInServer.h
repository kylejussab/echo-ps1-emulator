#pragma once

#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// A tiny web server for signing in from a phone. The sign-in screen shows its address as a QR code; the phone opens it, types the
// RetroAchievements username and password into a form, and they arrive here.
//
// Meant to run for a minute or two and stop: start() when the screen opens, stop() when it closes. While it runs:
//  - It listens on this machine's address on the local network, on a port the system picks. Nothing outside the network can reach it.
//  - Every address it serves starts with a random token, so only a phone that scanned the code (or read the address off the screen) gets in.
//  - It never stores or prints what the phone sends. The password only leaves it through takeEvents().
//
// The server runs on its own threads. Everything else is called from the main thread, and the events are handed over through a queue:
// wake is called (from a server thread) when there is something to take, so the main loop can wake up and call takeEvents().
class SignInServer {
public:
	// What happened on the phone
	struct Event {
		enum class Type {
			PhoneConnected, // the phone opened the page (only reported once)
			Credentials     // the form was submitted
		};

		Type type = Type::PhoneConnected;
		std::string username; // Credentials only
		std::string password; // Credentials only
	};

	// What the phone's page shows after it submitted the form. App keeps it up to date with setLoginState().
	enum class LoginState { Waiting, SigningIn, Failed, Succeeded };

	SignInServer();
	~SignInServer();

	SignInServer(const SignInServer&) = delete;
	SignInServer& operator=(const SignInServer&) = delete;

	// Starts listening. wake is called from a server thread whenever an event is waiting, so it must be thread-safe (pushing an SDL event is).
	// address: the local address to listen on. Empty means this machine's address on the network, which is what the QR code needs.
	// Returns false when there is no network to listen on or the socket can't be opened; error then says why.
	bool start(std::function<void()> wake, std::string& error, const std::string& address = std::string());

	// Stops listening and forgets the token. Safe to call when it isn't running.
	void stop();

	bool isRunning() const;

	// The address for the phone, with the token: http://192.168.1.23:49152/3fa91c07b2de. Empty while it isn't running.
	std::string url() const;

	// What happened since the last call, oldest first
	std::vector<Event> takeEvents();

	// Tells the phone's page how the sign-in is going. message is shown for Failed.
	void setLoginState(LoginState state, const std::string& message = std::string());

	// Internal: what the server's threads share. It is only named here so the .cpp's helpers can use it.
	struct Shared;

private:
	std::shared_ptr<Shared> m_shared; // reference counted, so a connection still being answered can't outlive it
	std::thread m_thread;
};
