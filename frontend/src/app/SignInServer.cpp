#include "app/SignInServer.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstring>
#include <mutex>
#include <random>
#include <SDL3/SDL.h>

#ifdef _WIN32
	#include <winsock2.h>
	#include <ws2tcpip.h>
	using SocketHandle = SOCKET;
	static const SocketHandle invalidSocket = INVALID_SOCKET;
	static void closeSocket(SocketHandle socket) { closesocket(socket); }
	static const int sendFlags = 0;
#else
	#include <arpa/inet.h>
	#include <netinet/in.h>
	#include <sys/select.h>
	#include <sys/socket.h>
	#include <sys/time.h>
	#include <unistd.h>
	using SocketHandle = int;
	static const SocketHandle invalidSocket = -1;
	static void closeSocket(SocketHandle socket) { ::close(socket); }
	#ifdef MSG_NOSIGNAL
		static const int sendFlags = MSG_NOSIGNAL; // a phone that hangs up mid-answer must not kill the app
	#else
		static const int sendFlags = 0; // macOS: SO_NOSIGPIPE is set on each connection instead
	#endif
#endif

#ifdef __APPLE__
	#include <dns_sd.h>
#endif

namespace {

constexpr size_t maxRequestBytes = 8192;   // headers and body together
constexpr size_t maxUsernameBytes = 64;
constexpr size_t maxPasswordBytes = 256;
constexpr int maxConnections = 24;         // answered at once. Phones open a few spare connections that never send anything.
constexpr double maxSecondsPerConnection = 8.0; // a connection that dribbles bytes can't hold a slot for longer than this
const char* friendlyHostName = "echoemulator.local"; // answered with mDNS. The same name is spelled out in answerNameQuery's reply.
constexpr unsigned short mdnsPort = 5353;
const char* mdnsGroup = "224.0.0.251";
const char* signInPagePath = "web/signin.html";


bool startSockets() {
#ifdef _WIN32
	static const bool ok = [] { WSADATA data; return WSAStartup(MAKEWORD(2, 2), &data) == 0; }();
	return ok;
#else
	return true;
#endif
}

void setReceiveTimeout(SocketHandle socket, int milliseconds) {
#ifdef _WIN32
	const DWORD timeout = static_cast<DWORD>(milliseconds);
	setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
	timeval timeout{};
	timeout.tv_sec = milliseconds / 1000;
	timeout.tv_usec = (milliseconds % 1000) * 1000;
	setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
#endif
}

// This machine's address on the local network: the address the system would send from to reach the internet, or failing that a home router.
// Connecting a UDP socket sends nothing, it only makes the system pick the route.
std::string findLocalAddress() {
	const char* probes[] = { "8.8.8.8", "192.168.0.1", "192.168.1.1", "10.0.0.1" };

	for (const char* probe : probes) {
		const SocketHandle probeSocket = socket(AF_INET, SOCK_DGRAM, 0);
		if (probeSocket == invalidSocket) continue;

		std::string found;
		sockaddr_in remote{};
		remote.sin_family = AF_INET;
		remote.sin_port = htons(53);
		inet_pton(AF_INET, probe, &remote.sin_addr);

		if (connect(probeSocket, reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) == 0) {
			sockaddr_in local{};
			socklen_t length = sizeof(local);
			if (getsockname(probeSocket, reinterpret_cast<sockaddr*>(&local), &length) == 0) {
				char text[INET_ADDRSTRLEN] = {};
				inet_ntop(AF_INET, &local.sin_addr, text, sizeof(text));
				found = text;
			}
		}
		closeSocket(probeSocket);

		if (!found.empty() && found != "0.0.0.0" && found.rfind("127.", 0) != 0) return found;
	}
	return std::string();
}

std::string makeToken() {
	static const char digits[] = "0123456789abcdef";
	std::random_device random;
	std::string token;
	for (int i = 0; i < 12; ++i) token.push_back(digits[random() % 16]);
	return token;
}

std::string urlDecode(const std::string& text) {
	std::string result;
	for (size_t i = 0; i < text.size(); ++i) {
		if (text[i] == '+') {
			result.push_back(' ');
		}
		else if (text[i] == '%' && i + 2 < text.size() && std::isxdigit(static_cast<unsigned char>(text[i + 1])) && std::isxdigit(static_cast<unsigned char>(text[i + 2]))) {
			result.push_back(static_cast<char>(std::stoi(text.substr(i + 1, 2), nullptr, 16)));
			i += 2;
		}
		else {
			result.push_back(text[i]);
		}
	}
	return result;
}

// The value of one field of a form body ("username=a&password=b"), decoded
bool formField(const std::string& body, const std::string& name, std::string& value) {
	size_t start = 0;
	while (start <= body.size()) {
		size_t end = body.find('&', start);
		if (end == std::string::npos) end = body.size();

		const std::string pair = body.substr(start, end - start);
		const size_t equals = pair.find('=');
		if (equals != std::string::npos && urlDecode(pair.substr(0, equals)) == name) {
			value = urlDecode(pair.substr(equals + 1));
			return true;
		}
		start = end + 1;
	}
	return false;
}

std::string lowercase(std::string text) {
	std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return text;
}

std::string trim(const std::string& text) {
	size_t first = 0, last = text.size();
	while (first < last && std::isspace(static_cast<unsigned char>(text[first]))) ++first;
	while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1]))) --last;
	return text.substr(first, last - first);
}

std::string jsonEscape(const std::string& text) {
	std::string result;
	for (unsigned char c : text) {
		if (c == '"' || c == '\\') { result.push_back('\\'); result.push_back(static_cast<char>(c)); }
		else if (c < 0x20) result += ' ';
		else result.push_back(static_cast<char>(c));
	}
	return result;
}

// A socket listening for the phone, or invalidSocket when that address and port can't be had
SocketHandle openListener(in_addr address, unsigned short port) {
	const SocketHandle listener = socket(AF_INET, SOCK_STREAM, 0);
	if (listener == invalidSocket) return invalidSocket;

#ifndef _WIN32
	// Lets port 80 be taken again right after the last sign in screen closed. On Windows this option would share a port that is in use.
	const int on = 1;
	setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#endif

	sockaddr_in local{};
	local.sin_family = AF_INET;
	local.sin_port = htons(port);
	local.sin_addr = address;
	if (bind(listener, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0 || listen(listener, 8) != 0) {
		closeSocket(listener);
		return invalidSocket;
	}
	return listener;
}

#ifdef __APPLE__
// Bonjour requires a callback. Echo doesn't read the replies, so there is nothing to do in it.
void DNSSD_API nameReply(DNSServiceRef, DNSRecordRef, DNSServiceFlags, DNSServiceErrorType, void*) {}

// Has macOS answer for the friendly name until the returned connection is deallocated. nullptr when it can't.
DNSServiceRef registerName(in_addr hostAddress) {
	DNSServiceRef connection = nullptr;
	if (DNSServiceCreateConnection(&connection) != kDNSServiceErr_NoError) return nullptr;

	DNSRecordRef record = nullptr;
	if (DNSServiceRegisterRecord(connection, &record, kDNSServiceFlagsUnique, kDNSServiceInterfaceIndexAny, friendlyHostName,
			kDNSServiceType_A, kDNSServiceClass_IN, sizeof(hostAddress), &hostAddress, 120, nameReply, nullptr) != kDNSServiceErr_NoError) {
		DNSServiceRefDeallocate(connection);
		return nullptr;
	}
	return connection;
}
#else

// A socket that hears the network's mDNS questions, or invalidSocket when it can't be had
SocketHandle openResponder(in_addr hostAddress) {
	const SocketHandle responder = socket(AF_INET, SOCK_DGRAM, 0);
	if (responder == invalidSocket) return invalidSocket;

	// The system's own mDNS service uses this port too, so it has to be shared
	const int on = 1;
	setsockopt(responder, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof(on));
	#ifdef SO_REUSEPORT
		setsockopt(responder, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on));
	#endif

	sockaddr_in local{};
	local.sin_family = AF_INET;
	local.sin_port = htons(mdnsPort);

	ip_mreq membership{};
	inet_pton(AF_INET, mdnsGroup, &membership.imr_multiaddr);
	membership.imr_interface = hostAddress;

	if (bind(responder, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0
		|| setsockopt(responder, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&membership), sizeof(membership)) != 0) {
		closeSocket(responder);
		return invalidSocket;
	}

	const int hops = 255;
	setsockopt(responder, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&hostAddress), sizeof(hostAddress));
	setsockopt(responder, IPPROTO_IP, IP_MULTICAST_TTL, reinterpret_cast<const char*>(&hops), sizeof(hops));
	return responder;
}
#endif

// Reads the name at position in a DNS packet and moves position past it. False when the packet is malformed.
bool readName(const unsigned char* packet, size_t size, size_t& position, std::string& name) {
	name.clear();
	size_t cursor = position;
	bool jumped = false;

	for (int step = 0; step < 32 && cursor < size; ++step) {
		const unsigned char length = packet[cursor];
		if ((length & 0xC0) == 0xC0) { // the rest of the name is earlier in the packet
			if (cursor + 1 >= size) return false;
			if (!jumped) position = cursor + 2;
			jumped = true;
			cursor = (static_cast<size_t>(length & 0x3F) << 8) | packet[cursor + 1];
		}
		else if (length == 0) {
			if (!jumped) position = cursor + 1;
			return true;
		}
		else {
			if (cursor + 1 + length > size) return false;
			if (!name.empty()) name.push_back('.');
			name.append(reinterpret_cast<const char*>(packet + cursor + 1), length);
			cursor += 1 + length;
		}
	}
	return false;
}

// Reads one mDNS packet, and when it asks for our name, tells the network our address
void answerNameQuery(SocketHandle responder, in_addr hostAddress) {
	unsigned char packet[1500];
	const int received = static_cast<int>(recv(responder, reinterpret_cast<char*>(packet), sizeof(packet), 0));
	if (received < 12 || (packet[2] & 0x80)) return; // too short, or somebody's answer

	const int questionCount = (packet[4] << 8) | packet[5];
	size_t position = 12;
	std::string name;
	bool asked = false;
	for (int question = 0; question < questionCount && !asked; ++question) {
		if (!readName(packet, static_cast<size_t>(received), position, name)) return;
		position += 4; // type and class
		asked = lowercase(name) == friendlyHostName;
	}
	if (!asked) return;

	unsigned char reply[] = {
		// Header: a response with one answer and one additional record
		0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 1,
		// Answer: echoemulator.local, type A, for 120 seconds. The four zeros are filled in with the address.
		12, 'e', 'c', 'h', 'o', 'e', 'm', 'u', 'l', 'a', 't', 'o', 'r', 5, 'l', 'o', 'c', 'a', 'l', 0,
		0, 1, 0x80, 1, 0, 0, 0, 120, 0, 4, 0, 0, 0, 0,
		// Additional (NSEC): the name has an A record and nothing else, so a phone doesn't wait around for an IPv6 address
		0xC0, 12, 0, 47, 0x80, 1, 0, 0, 0, 120, 0, 5, 0xC0, 12, 0, 1, 0x40
	};
	std::memcpy(reply + 42, &hostAddress, 4);

	sockaddr_in group{};
	group.sin_family = AF_INET;
	group.sin_port = htons(mdnsPort);
	inet_pton(AF_INET, mdnsGroup, &group.sin_addr);
	sendto(responder, reinterpret_cast<const char*>(reply), sizeof(reply), 0, reinterpret_cast<sockaddr*>(&group), sizeof(group));
}

// Where the phone's pages live. Everything the server answers starts with this.
std::string pagePath(const std::string& token) {
	return "/signin/" + token;
}

// ---- The pages. Plain on purpose: the phone's page gets its look later. ----

const char* pageStart =
	"<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
	"<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
	"<title>Echo</title></head><body>";
const char* pageEnd = "</body></html>";

// The phone's page, read from the app's files. Empty when it can't be read.
std::string loadSignInPage() {
	const char* basePath = SDL_GetBasePath();
	if (!basePath) return std::string();

	size_t size = 0;
	void* data = SDL_LoadFile((std::string(basePath) + signInPagePath).c_str(), &size);
	if (!data) return std::string();

	const std::string page(static_cast<const char*>(data), size);
	SDL_free(data);
	return page;
}

} // namespace


// What the server's threads share with the main thread
struct SignInServer::Shared {
	std::mutex mutex;                  // guards everything below except the atomics
	std::vector<Event> events;
	LoginState state = LoginState::Waiting;
	std::string message;
	bool phoneSeen = false;
	std::string token;
	std::string url;
	std::function<void()> wake;

	std::string page; // set before the server thread starts, and not changed after
	std::atomic<bool> running{ false };
	std::atomic<int> connections{ 0 };
	SocketHandle listener = invalidSocket;

	#ifdef __APPLE__
		DNSServiceRef nameRegistration = nullptr;
	#endif

	void push(Event event) {
		{
			std::lock_guard<std::mutex> lock(mutex);
			events.push_back(std::move(event));
		}
		if (wake) wake();
	}
};


namespace {

void sendAll(SocketHandle client, const std::string& data) {
	size_t sent = 0;
	while (sent < data.size()) {
		const int count = static_cast<int>(send(client, data.data() + sent, static_cast<int>(data.size() - sent), sendFlags));
		if (count <= 0) return;
		sent += static_cast<size_t>(count);
	}
}

void respond(SocketHandle client, int code, const char* reason, const char* contentType, const std::string& body) {
	std::string response = "HTTP/1.1 " + std::to_string(code) + " " + reason + "\r\n";
	response += std::string("Content-Type: ") + contentType + "\r\n";
	response += "Content-Length: " + std::to_string(body.size()) + "\r\n";
	response += "Cache-Control: no-store\r\n";
	response += "Referrer-Policy: no-referrer\r\n";
	response += "X-Content-Type-Options: nosniff\r\n";
	response += "Connection: close\r\n\r\n";
	response += body;
	sendAll(client, response);
}

void respondHtml(SocketHandle client, int code, const char* reason, const std::string& body) {
	respond(client, code, reason, "text/html; charset=utf-8", body);
}

// A link that leads nowhere. With the sign-in page's HTML given, it is sent with the page's "expired" switch turned on (the
// data-expired attribute on <body>). With none, or when the page has no such switch, it is the plain message.
void respondNotFound(SocketHandle client, const std::string& page = std::string()) {
	const std::string off = "data-expired=\"false\"";
	const size_t at = page.find(off);
	if (at == std::string::npos) {
		respondHtml(client, 404, "Not Found", std::string(pageStart) + "<p>Nothing here.</p>" + pageEnd);
		return;
	}

	std::string expired = page;
	expired.replace(at, off.size(), "data-expired=\"true\"");
	respondHtml(client, 404, "Not Found", expired);
}

// /signin/<anything>, with or without a trailing slash: a phone opening a link. Not /status, /login or /favicon.ico.
bool looksLikePageLink(const std::string& path) {
	const std::string prefix = "/signin/";
	if (path.compare(0, prefix.size(), prefix) != 0) return false;

	const std::string rest = path.substr(prefix.size());
	const size_t slash = rest.find('/');
	return !rest.empty() && (slash == std::string::npos || slash == rest.size() - 1);
}

// Reads one request (headers, and the body when there is one). Returns false when it isn't a usable request. Nothing is answered here.
bool readRequest(SocketHandle client, std::string& method, std::string& path, std::string& body, int& failureCode) {
	failureCode = 400;
	const auto began = std::chrono::steady_clock::now();
	auto tooSlow = [&began] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() > maxSecondsPerConnection; };

	std::string data;
	size_t headerEnd = std::string::npos;
	char buffer[1024];

	while (headerEnd == std::string::npos) {
		if (data.size() > maxRequestBytes) { failureCode = 431; return false; }
		if (tooSlow()) return false;

		const int count = static_cast<int>(recv(client, buffer, sizeof(buffer), 0));
		if (count <= 0) return false; // closed, or nothing arrived in time (a phone's speculative connection)
		data.append(buffer, static_cast<size_t>(count));
		headerEnd = data.find("\r\n\r\n");
	}

	if (headerEnd > maxRequestBytes) { failureCode = 431; return false; }

	const std::string head = data.substr(0, headerEnd);
	body = data.substr(headerEnd + 4);

	// Request line: METHOD target HTTP/1.x
	const size_t lineEnd = head.find("\r\n");
	const std::string requestLine = head.substr(0, lineEnd == std::string::npos ? head.size() : lineEnd);
	const size_t firstSpace = requestLine.find(' ');
	const size_t secondSpace = firstSpace == std::string::npos ? std::string::npos : requestLine.find(' ', firstSpace + 1);
	if (firstSpace == std::string::npos || secondSpace == std::string::npos) return false;

	method = requestLine.substr(0, firstSpace);
	std::string target = requestLine.substr(firstSpace + 1, secondSpace - firstSpace - 1);
	const size_t query = target.find('?');
	path = query == std::string::npos ? target : target.substr(0, query);

	// Content-Length, if any
	size_t contentLength = 0;
	size_t position = lineEnd == std::string::npos ? head.size() : lineEnd + 2;
	while (position < head.size()) {
		size_t end = head.find("\r\n", position);
		if (end == std::string::npos) end = head.size();
		const std::string header = head.substr(position, end - position);
		const size_t colon = header.find(':');
		if (colon != std::string::npos && lowercase(header.substr(0, colon)) == "content-length") {
			const std::string number = trim(header.substr(colon + 1));
			if (number.empty() || number.size() > 6 || number.find_first_not_of("0123456789") != std::string::npos) return false;
			contentLength = static_cast<size_t>(std::stoul(number));
		}
		position = end + 2;
	}
	if (contentLength > maxRequestBytes) { failureCode = 413; return false; }

	while (body.size() < contentLength) {
		if (tooSlow()) return false;
		const int count = static_cast<int>(recv(client, buffer, sizeof(buffer), 0));
		if (count <= 0) return false;
		body.append(buffer, static_cast<size_t>(count));
	}
	body.resize(contentLength);
	return true;
}

void answer(const std::shared_ptr<SignInServer::Shared>& shared, SocketHandle client) {
	setReceiveTimeout(client, 3000);
#ifdef SO_NOSIGPIPE
	int on = 1;
	setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif

	std::string method, path, body;
	int failureCode = 400;
	if (!readRequest(client, method, path, body, failureCode)) {
		if (failureCode == 413) respondHtml(client, 413, "Payload Too Large", "Too large.");
		else if (failureCode == 431) respondHtml(client, 431, "Request Header Fields Too Large", "Too large.");
		return; // anything else is a connection that never said anything usable: closed without an answer
	}

	std::string token;
	{
		std::lock_guard<std::mutex> lock(shared->mutex);
		token = shared->token;
	}
	if (!shared->running || token.empty()) { respondNotFound(client); return; }

	const std::string base = pagePath(token);

	// The form. The first time a phone gets it, the screen is told.
	if (method == "GET" && (path == base || path == base + "/")) {
		bool firstTime = false;
		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			firstTime = !shared->phoneSeen;
			shared->phoneSeen = true;
		}
		if (firstTime) shared->push(SignInServer::Event{ SignInServer::Event::Type::PhoneConnected, "", "" });
			respondHtml(client, 200, "OK", shared->page);
		return;
	}

	// The form was sent
	if (method == "POST" && path == base + "/login") {
		std::string username, password;
		formField(body, "username", username);
		formField(body, "password", password);
		username = trim(username);

		if (username.empty() || password.empty() || username.size() > maxUsernameBytes || password.size() > maxPasswordBytes) {
			respond(client, 400, "Bad Request", "text/plain", "");
			return;
		}

		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			if (shared->state == SignInServer::LoginState::SigningIn || shared->state == SignInServer::LoginState::Succeeded) {
				// One sign in at a time, and none after one worked
				respond(client, 409, "Conflict", "text/plain", "");
				return;
			}
			shared->state = SignInServer::LoginState::SigningIn;
			shared->message.clear();
		}

		shared->push(SignInServer::Event{ SignInServer::Event::Type::Credentials, username, password });
		respond(client, 200, "OK", "text/plain", "");
		return;
	}

	// What the status page asks every second
	if (method == "GET" && path == base + "/status") {
		std::string state = "waiting", message;
		{
			std::lock_guard<std::mutex> lock(shared->mutex);
			switch (shared->state) {
				case SignInServer::LoginState::Waiting:   state = "waiting"; break;
				case SignInServer::LoginState::SigningIn: state = "signingIn"; break;
				case SignInServer::LoginState::Failed:    state = "failed"; break;
				case SignInServer::LoginState::Succeeded: state = "succeeded"; break;
			}
			message = shared->message;
		}
		respond(client, 200, "OK", "application/json", "{\"state\":\"" + state + "\",\"message\":\"" + jsonEscape(message) + "\"}");
		return;
	}

	respondNotFound(client, method == "GET" && looksLikePageLink(path) ? shared->page : std::string());
}

} // namespace


SignInServer::SignInServer() = default;

SignInServer::~SignInServer() { stop(); }


bool SignInServer::start(std::function<void()> wake, std::string& error, const std::string& address) {
	stop();

	const std::string page = loadSignInPage();
	if (page.empty()) { error = "The sign-in page is missing."; return false; }

	if (!startSockets()) { error = "The network could not be started."; return false; }

	const bool onNetwork = address.empty();
	const std::string host = onNetwork ? findLocalAddress() : address;
	if (host.empty()) { error = "Echo isn't connected to a network."; return false; }

	in_addr hostAddress{};
	const bool validAddress = inet_pton(AF_INET, host.c_str(), &hostAddress) == 1;

	// Port 80 keeps the port number out of the address. macOS only allows it without root when listening on every interface.
	// When it is taken (or not allowed), the system picks a port instead.
	SocketHandle listener = invalidSocket;
	if (validAddress && onNetwork) listener = openListener(in_addr{}, 80);
	if (validAddress && listener == invalidSocket) listener = openListener(hostAddress, 0);
	if (listener == invalidSocket) { error = "Echo couldn't start listening on the network."; return false; }

	sockaddr_in bound{};
	socklen_t length = sizeof(bound);
	getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &length);
	const unsigned short port = ntohs(bound.sin_port);

	auto shared = std::make_shared<Shared>();
	SocketHandle responder = invalidSocket; // only used where Echo answers for the name itself
	bool hasFriendlyName = false;
	if (onNetwork) {
	#ifdef __APPLE__
			shared->nameRegistration = registerName(hostAddress);
			hasFriendlyName = shared->nameRegistration != nullptr;
	#else
			responder = openResponder(hostAddress);
			hasFriendlyName = responder != invalidSocket;
	#endif
	}

	// Without something answering for the friendly name it would lead nowhere, so the address is shown as numbers
	const std::string shownHost = hasFriendlyName ? friendlyHostName : host;
	shared->token = makeToken();
	shared->page = page;
	shared->url = "http://" + shownHost + (port == 80 ? "" : ":" + std::to_string(port)) + pagePath(shared->token);
	shared->wake = std::move(wake);
	shared->listener = listener;
	shared->running = true;
	m_shared = shared;

	m_thread = std::thread([shared, responder, hostAddress]() {
		while (shared->running) {
			fd_set readable;
			FD_ZERO(&readable);
			FD_SET(shared->listener, &readable);
			SocketHandle highest = shared->listener;
			if (responder != invalidSocket) {
				FD_SET(responder, &readable);
				if (responder > highest) highest = responder;
			}
			timeval timeout{};
			timeout.tv_sec = 0;
			timeout.tv_usec = 200 * 1000;

			// 200 ms at a time, so stop() is noticed quickly
			if (select(static_cast<int>(highest) + 1, &readable, nullptr, nullptr, &timeout) <= 0) continue;

			if (responder != invalidSocket && FD_ISSET(responder, &readable)) answerNameQuery(responder, hostAddress);
			if (!FD_ISSET(shared->listener, &readable)) continue;

			const SocketHandle client = accept(shared->listener, nullptr, nullptr);
			if (client == invalidSocket) continue;

			//  - It answers on this machine's address on the local network, as http://echoemulator.local (mDNS) on port 80, or a port the system picks if 80 can't be had.
			sockaddr_in reached{};
			socklen_t reachedLength = sizeof(reached);
			const bool onOurAddress = getsockname(client, reinterpret_cast<sockaddr*>(&reached), &reachedLength) == 0 && reached.sin_addr.s_addr == hostAddress.s_addr;

			if (!onOurAddress || shared->connections >= maxConnections) { closeSocket(client); continue; }
			++shared->connections;

			// One thread per connection: a phone that opens a connection and says nothing can't hold up the one that has something to say
			std::thread([shared, client]() {
				answer(shared, client);
				closeSocket(client);
				--shared->connections;
			}).detach();
		}
		closeSocket(shared->listener);
		if (responder != invalidSocket) closeSocket(responder);
	});

	return true;
}


void SignInServer::stop() {
	if (!m_shared) return;

	{
		std::lock_guard<std::mutex> lock(m_shared->mutex);
		m_shared->token.clear(); // a connection that is still being answered finds nothing
		m_shared->url.clear();
	}
	m_shared->running = false;
	if (m_thread.joinable()) m_thread.join();
	#ifdef __APPLE__
		if (m_shared->nameRegistration) DNSServiceRefDeallocate(m_shared->nameRegistration);
	#endif
	m_shared.reset();
}


bool SignInServer::isRunning() const {
	return m_shared && m_shared->running;
}


// The address for the phone, with the token: http://echoemulator.local/signin/3fa91c07b2de. Empty while it isn't running.
std::string SignInServer::url() const {
	if (!m_shared) return std::string();
	std::lock_guard<std::mutex> lock(m_shared->mutex);
	return m_shared->url;
}


std::vector<SignInServer::Event> SignInServer::takeEvents() {
	std::vector<Event> taken;
	if (!m_shared) return taken;

	std::lock_guard<std::mutex> lock(m_shared->mutex);
	taken.swap(m_shared->events);
	return taken;
}


void SignInServer::setLoginState(LoginState state, const std::string& message) {
	if (!m_shared) return;

	std::lock_guard<std::mutex> lock(m_shared->mutex);
	m_shared->state = state;
	m_shared->message = message;
}
