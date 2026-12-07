#include "SpotifyAuthRetriever.h"

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

SpotifyAuth SpotifyAuthRetriever::GetAuth(const std::string& url)
{
    QCoreApplication* app = QCoreApplication::instance();
    if (app == nullptr || QCoreApplication::closingDown() || NetworkRequest::IsShuttingDown()) {
        Logger::Warning("Could not retrieve spotify auth: QCoreApplication is not running");
        return SpotifyAuth();
    }

    uint64_t startGen = NetworkRequest::GetCancelGeneration();

    struct AuthWaitState
    {
        std::mutex Mutex;
        std::condition_variable Cv;
        bool Done = false;
        bool FoundAll = false;
        SpotifyAuth Auth;
        std::string MobileJsUrl;
    };

    std::shared_ptr<AuthWaitState> state = std::make_shared<AuthWaitState>();

    auto retrieveOnMainThread = [state, url, startGen]() {
        auto finish = [&]() {
            {
                std::lock_guard<std::mutex> lock(state->Mutex);
                state->Done = true;
            }
            state->Cv.notify_all();
        };

        QCoreApplication* mainApp = QCoreApplication::instance();
        if (mainApp == nullptr || QCoreApplication::closingDown() ||
            NetworkRequest::IsShuttingDown() || NetworkRequest::GetCancelGeneration() != startGen) {
            finish();
            return;
        }

        std::unique_ptr<QWebEngineProfile> webProfile = std::make_unique<QWebEngineProfile>();
        webProfile->setHttpUserAgent(QString::fromStdString(USER_AGENT));

        std::unique_ptr<SpotifyAuthInterceptor> interceptor = std::make_unique<SpotifyAuthInterceptor>();
        webProfile->setUrlRequestInterceptor(interceptor.get());

        std::unique_ptr<QWebEnginePage> webPage = std::make_unique<QWebEnginePage>(webProfile.get());

        // Connect before loading so we cannot miss ValuesRetrieved
        QEventLoop loop;
        QObject::connect(interceptor.get(), &SpotifyAuthInterceptor::ValuesRetrieved, &loop, &QEventLoop::quit, Qt::QueuedConnection);
        QObject::connect(mainApp, &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit);
        QTimer::singleShot(TIMEOUT_MS, &loop, &QEventLoop::quit);

        // Poll every 100ms so playlist cancellation or app shutdown quits WebEngine immediately
        QTimer cancelPoll;
        QObject::connect(&cancelPoll, &QTimer::timeout, &loop, [&]() {
            if (QCoreApplication::closingDown() || NetworkRequest::IsShuttingDown() ||
                NetworkRequest::GetCancelGeneration() != startGen) {
                loop.quit();
            }
        });
        cancelPoll.start(100);

        webPage->load(QUrl(QString::fromStdString(url)));
        loop.exec();

        cancelPoll.stop();

        // Stop page and detach interceptor before tearing down QWebEngine objects
        webPage->triggerAction(QWebEnginePage::Stop);
        webProfile->setUrlRequestInterceptor(nullptr);
        {
            std::lock_guard<std::mutex> lock(state->Mutex);
            state->FoundAll = interceptor->CopyValues(state->Auth.Authorization, state->Auth.ClientToken, state->MobileJsUrl);
        }

        webPage.reset();
        webProfile.reset();
        interceptor.reset();

        finish();
    };

    if (QThread::currentThread() != app->thread()) {
        // Use QueuedConnection + timed wait instead of BlockingQueuedConnection so app shutdown can never deadlock
        bool posted = QMetaObject::invokeMethod(app, retrieveOnMainThread, Qt::QueuedConnection);
        if (!posted) {
            Logger::Warning("Could not retrieve spotify auth: failed to dispatch to main thread");
            return SpotifyAuth();
        }

        std::unique_lock<std::mutex> lock(state->Mutex);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(TIMEOUT_MS + 3000);
        while (!state->Done) {
            if (QCoreApplication::closingDown() || NetworkRequest::IsShuttingDown() ||
                NetworkRequest::GetCancelGeneration() != startGen) {
                return SpotifyAuth();
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                Logger::Warning("Timed out waiting for spotify auth on main thread");
                return SpotifyAuth();
            }
            state->Cv.wait_for(lock, std::chrono::milliseconds(100));
        }
    } else {
        retrieveOnMainThread();
    }

    if (QCoreApplication::closingDown() || NetworkRequest::IsShuttingDown() ||
        NetworkRequest::GetCancelGeneration() != startGen) {
        return SpotifyAuth();
    }

    SpotifyAuth auth;
    std::string mobileJsUrl;
    bool foundAll = false;
    {
        std::lock_guard<std::mutex> lock(state->Mutex);
        foundAll = state->FoundAll;
        auth = state->Auth;
        mobileJsUrl = state->MobileJsUrl;
    }

    if (!foundAll || mobileJsUrl.empty()) {
        Logger::Warning("Could not retrieve spotify auth");
        return SpotifyAuth();
    }

    // Get mobile js for playlist query sha256Hash, cannot get response body from QWebEnginePage so this is the next best thing
    NetworkRequest mobileJsRequest;
    mobileJsRequest.Url = mobileJsUrl;
    mobileJsRequest.SetHeader("User-Agent", USER_AGENT);

    NetworkResponse mobileJsResponse = mobileJsRequest.Get();
    std::string mobileJs = mobileJsResponse.Body;
    if (mobileJs.empty()) {
        Logger::Warning("Could not retrieve spotify auth: mobile js response was empty");
        return SpotifyAuth();
    }

    std::smatch matches;
    if (!std::regex_search(mobileJs, matches, std::regex(PLAYLIST_QUERY_REGEX))) {
        Logger::Warning("Could not retrieve spotify auth: playlist query hash not found");
        return SpotifyAuth();
    }
    auth.PlaylistQueryHash = matches[1];

    return auth;
}