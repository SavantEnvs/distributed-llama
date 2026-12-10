// OpenAI-style /v1/chat/completions request handling of dllama-api: the HTTP body goes through
// parseBodyJson (src/http.cpp) and then parseInferenceParams / parseChatMessages
// (src/dllama-api.hpp), exactly as ApiServer does in src/dllama-api.cpp. The same JSON is also
// fed to tryParseToolCallsFromJson, which dllama-api applies to JSON fragments found in the
// model's output, and the parsed request is serialized back with the header's to_json writers.
//
// dllama-api.hpp defines non-inline functions, so it is included in this one TU only.
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "http.hpp"
#include "dllama-api.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    const std::string body(reinterpret_cast<const char *>(data), size);
    try {
        json request = parseBodyJson(body);

        std::vector<ToolCall> calls;
        if (tryParseToolCallsFromJson(request, calls)) {
            json out = calls;
            (void)out.dump();
        }

        InferenceParams params = parseInferenceParams(request, 0.8f, 0.9f, 0);
        json messages = params.messages;
        json tools = params.tools;
        (void)messages.dump();
        (void)tools.dump();
        for (const ChatMessage &msg : params.messages) {
            ChatMessageDelta delta(msg.role, msg.content);
            json d = delta;
            (void)d.dump();
        }
    } catch (const std::exception &) {
        // ApiServer answers a bad request with an HTTP error; nothing more happens.
    }
    return 0;
}
