#include <curl/curl.h>
#include <utility>
#include "AchievementsHttp.h"

namespace {

/// @brief libcurl write callback: appends the received bytes to the std::string passed as userData.
size_t appendToString(char* data, size_t size, size_t count, void* userData) {
    static_cast<std::string*>(userData)->append(data, size * count);
    return size * count;
}


/// @brief libcurl progress callback: returning non-zero aborts the transfer. Lets the destructor stop a request that is in flight instead of waiting for its timeout.
int abortIfStopping(void* userData, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<std::atomic<bool>*>(userData)->load() ? 1 : 0;
}

} // namespace


HttpWorker::HttpWorker() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    worker = std::thread(&HttpWorker::run, this);
}


HttpWorker::~HttpWorker() {
    {
        std::lock_guard<std::mutex> lock(mutex);
        stopping = true;
    }
    wake.notify_all();
    worker.join();
    curl_global_cleanup();
}


void HttpWorker::submit(std::string url, std::string postData, bool isPost, std::string userAgent, Completion onComplete) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        Request request;
        request.url = std::move(url);
        request.postData = std::move(postData);
        request.isPost = isPost;
        request.userAgent = std::move(userAgent);
        request.onComplete = std::move(onComplete);
        pending.push_back(std::move(request));
    }
    wake.notify_one();
}


void HttpWorker::deliverLocally(Response response, Completion onComplete) {
    publish(Finished{std::move(onComplete), std::move(response)});
}


void HttpWorker::setWakeCallback(std::function<void()> callback) {
    std::lock_guard<std::mutex> lock(mutex);
    wakeCallback = std::move(callback);
}


void HttpWorker::publish(Finished finishedItem) {
    std::function<void()> wake;
    {
        std::lock_guard<std::mutex> lock(mutex);
        finished.push_back(std::move(finishedItem));
        wake = wakeCallback;
    }

    // Called without the lock held: the callback only has to push an event to the main loop
    if (wake) {
        wake();
    }
}


void HttpWorker::pumpCompleted() {
    // Take everything out under the lock, then run the callbacks without it: a callback can submit a new request, which locks again.
    std::deque<Finished> ready;
    {
        std::lock_guard<std::mutex> lock(mutex);
        ready.swap(finished);
    }

    for (Finished& item : ready) {
        item.onComplete(item.response);
    }
}


void HttpWorker::run() {
    CURL* curl = curl_easy_init();

    while (true) {
        Request request;
        {
            std::unique_lock<std::mutex> lock(mutex);
            wake.wait(lock, [this] { return stopping.load() || !pending.empty(); });
            if (stopping) {
                break;
            }
            request = std::move(pending.front());
            pending.pop_front();
        }

        Response response = perform(curl, request);
        publish(Finished{std::move(request.onComplete), std::move(response)});
    }

    curl_easy_cleanup(curl);
}


HttpWorker::Response HttpWorker::perform(CURL* curl, const Request& request) {
    Response response;

    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, request.url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, request.userAgent.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, appendToString);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.body);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L); // required when libcurl is used from a thread
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, abortIfStopping);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &stopping);

    if (request.isPost) {
        // libcurl sends application/x-www-form-urlencoded by default for POSTFIELDS, which is what the RetroAchievements API expects
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.postData.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(request.postData.size()));
    }

    const CURLcode result = curl_easy_perform(curl);
    if (result != CURLE_OK) {
        response.body.clear();
        response.errorMessage = curl_easy_strerror(result);
        return response;
    }

    long statusCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &statusCode);
    response.statusCode = static_cast<int>(statusCode);
    return response;
}
