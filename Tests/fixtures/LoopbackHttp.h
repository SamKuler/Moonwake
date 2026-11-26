#pragma once
#include <juce_core/juce_core.h>
#include <chrono>
#include <future>
#include <thread>

class LoopbackHttp
{
public:
    using Handler = std::function<void(juce::StreamingSocket&)>;

    explicit LoopbackHttp (Handler deliver) : requestRead (received.get_future())
    {
        if (! listener.createListener (0, "127.0.0.1")) return;
        port = listener.getBoundPort();
        worker = std::thread ([this, serve = std::move (deliver)]
        {
            const std::unique_ptr<juce::StreamingSocket> connection (listener.waitForNextConnection());
            if (connection == nullptr)
            {
                received.set_value ({});
                return;
            }
            received.set_value (readRequest (*connection));
            serve (*connection);
        });
    }

    ~LoopbackHttp()
    {
        listener.close();
        if (worker.joinable()) worker.join();
    }

    juce::String address() const { return "http://127.0.0.1:" + juce::String (port); }

    juce::String waitForRequest()
    {
        return requestRead.wait_for (std::chrono::seconds (3)) == std::future_status::ready
            ? requestRead.get() : juce::String();
    }

    static Handler reply (juce::String status, juce::String body, juce::String additionalHeaders = {})
    {
        return [code = std::move (status), content = std::move (body), headers = std::move (additionalHeaders)]
            (juce::StreamingSocket& socket)
        {
            const auto message = "HTTP/1.1 " + code
                + "\r\nConnection: close\r\nContent-Length: " + juce::String (content.getNumBytesAsUTF8())
                + "\r\n" + headers + "\r\n" + content;
            socket.write (message.toRawUTF8(), static_cast<int> (message.getNumBytesAsUTF8()));
        };
    }

private:
    static juce::String readRequest (juce::StreamingSocket& socket)
    {
        std::string request;
        while (request.size() < 65536 && socket.waitUntilReady (true, 1000) == 1)
        {
            char chunk[4096];
            const auto count = socket.read (chunk, sizeof (chunk), false);
            if (count <= 0) break;
            request.append (chunk, static_cast<size_t> (count));
            if (const auto headEnd = request.find ("\r\n\r\n"); headEnd != std::string::npos)
            {
                const auto head = juce::String (request.substr (0, headEnd)).toLowerCase();
                const auto contentLength = head.fromFirstOccurrenceOf ("\r\ncontent-length:", false, false).getIntValue();
                if (request.size() >= headEnd + 4 + static_cast<size_t> (contentLength)) break;
            }
        }
        return juce::String (request);
    }

    juce::StreamingSocket listener;
    int port = 0;
    std::promise<juce::String> received;
    std::future<juce::String> requestRead;
    std::thread worker;
};
