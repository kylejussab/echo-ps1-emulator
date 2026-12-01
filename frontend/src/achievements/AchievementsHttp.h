#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

typedef void CURL;


/// @brief Runs HTTP requests one at a time on a background thread and hands every result back to whichever thread calls pumpCompleted(). That keeps rc_client single-threaded: it is only ever touched from the thread that pumps.
class HttpWorker {
public:
    /// @brief The outcome of one request.
    struct Response {
        int statusCode = 0;         // 0 when no HTTP answer arrived at all (no network, timeout, TLS failure...)
        std::string body;
        std::string errorMessage;   // set when statusCode is 0
    };

    using Completion = std::function<void(const Response&)>;

    HttpWorker();
    ~HttpWorker();
    HttpWorker(const HttpWorker&) = delete;
    HttpWorker& operator=(const HttpWorker&) = delete;


    /// @brief Queues a request. Safe to call from any thread.
    /// @param url The full URL to request.
    /// @param postData The body of a POST request. Ignored when isPost is false.
    /// @param isPost True for POST, false for GET.
    /// @param userAgent The User-Agent header value.
    /// @param onComplete Called later, from pumpCompleted(), with the result. Always called exactly once unless the worker is destroyed first.
    void submit(std::string url, std::string postData, bool isPost, std::string userAgent, Completion onComplete);


    /// @brief Queues a result that was decided locally: nothing is sent, and onComplete runs from the next pumpCompleted() like any other. Safe to call from any thread.
    void deliverLocally(Response response, Completion onComplete);


    /// @brief Sets a function called (from the worker thread) whenever a result becomes ready, so a sleeping main loop can wake up and call pumpCompleted(). It must be thread-safe. Set it before submitting anything.
    void setWakeCallback(std::function<void()> callback);


    /// @brief Runs the completion callbacks of every request that has finished since the last call. Call this from the thread that owns rc_client, once per pass of the main loop.
    void pumpCompleted();

private:
    struct Request {
        std::string url;
        std::string postData;
        bool isPost = false;
        std::string userAgent;
        Completion onComplete;
    };

    struct Finished {
        Completion onComplete;
        Response response;
    };

    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Request> pending;
    std::deque<Finished> finished;
    std::function<void()> wakeCallback;
    std::atomic<bool> stopping{false};
    std::thread worker;


    /// @brief Adds a finished result to the queue and tells the main loop there is something to pump.
    void publish(Finished finishedItem);


    /// @brief The worker thread's main loop: take a request, perform it, queue its result.
    void run();


    /// @brief Performs one blocking request on the worker thread.
    /// @param curl The worker's reusable libcurl handle.
    /// @param request The request to perform.
    /// @return The response, or a statusCode of 0 plus an errorMessage if no HTTP answer arrived.
    Response perform(CURL* curl, const Request& request);
};
