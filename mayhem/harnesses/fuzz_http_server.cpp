// dllama-api's HTTP front end (src/http.cpp), driven through its public entry point
// HttpServer::run: readHttpRequest (header scan, Content-Length, body reads), parseRequest
// (request line, header map, JSON body via parseBodyJson), resolveRoute (method/path matching,
// CORS preflight, 404) and the response writers. The fuzz input is the raw bytes a client sends
// on one connection.
//
// The server runs once, in a background thread, on 127.0.0.1 (the port is picked by binding an
// ephemeral socket first). Routes mirror dllama-api's: POST /v1/chat/completions parses the
// request with parseInferenceParams exactly as ApiServer::parseRequest does (json errors become
// HttpRequestException) and answers with JSON or, for "stream": true, chunked SSE; GET /v1/models
// answers with the model list. Per input: connect, send, half-close, read the reply to EOF. The
// server closes the connection when its handler is done, so the read returns only once the
// request has been fully processed; no state survives between connections.
#include <arpa/inet.h>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <netinet/in.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "http.hpp"
#include "dllama-api.hpp"

static int gPort = -1;

static void completions(HttpRequest &request) {
    InferenceParams params;
    try {
        params = parseInferenceParams(request.parsedJson, 0.8f, 0.9f, 0);
    } catch (const nlohmann::json::exception &e) {
        throw HttpRequestException(e.what());
    }
    if (params.stream) {
        request.writeStreamStartChunk();
        for (const ChatMessage &msg : params.messages) {
            ChunkChoice choice;
            choice.delta = ChatMessageDelta(msg.role, msg.content);
            ChatCompletionChunk chunk(choice);
            request.writeStreamChunk("data: " + ((json)chunk).dump() + "\r\n\r\n");
        }
        request.writeStreamChunk("data: [DONE]");
        request.writeStreamEndChunk();
    } else {
        ChatMessage reply("assistant", params.messages.empty() ? std::string() : params.messages.back().content);
        Choice choice(reply);
        ChatUsage usage((int)params.messages.size(), 1, (int)params.messages.size() + 1);
        ChatCompletion completion(choice, usage);
        request.writeJson(((json)completion).dump());
    }
}

static void models(HttpRequest &request) {
    ModelList list(Model("model.m"));
    request.writeJson(((json)list).dump());
}

static int pickPort() {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    socklen_t len = sizeof(addr);
    if (s < 0 || bind(s, (sockaddr *)&addr, sizeof(addr)) != 0 || getsockname(s, (sockaddr *)&addr, &len) != 0) {
        perror("pickPort");
        abort();
    }
    close(s);
    return ntohs(addr.sin_port);
}

static int connectServer() {
    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(gPort);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return -1;
    if (connect(s, (sockaddr *)&addr, sizeof(addr)) != 0) {
        close(s);
        return -1;
    }
    return s;
}

extern "C" int LLVMFuzzerInitialize(int *, char ***) {
    signal(SIGPIPE, SIG_IGN);
    initSockets();
    gPort = pickPort();
    std::thread([]() {
        std::vector<Route> routes = {
            {"/v1/chat/completions", HttpMethod::METHOD_POST, completions},
            {"/v1/models", HttpMethod::METHOD_GET, models},
        };
        HttpServer server("127.0.0.1", gPort, routes);
        server.run();
    }).detach();
    // Wait until the server accepts connections (the listener is set up synchronously at the
    // top of run(); this only waits for the thread to get there).
    for (;;) {
        int s = connectServer();
        if (s >= 0) {
            close(s);
            break;
        }
        std::this_thread::yield();
    }
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    int s = connectServer();
    if (s < 0) {
        perror("connect");
        abort();
    }
    size_t off = 0;
    while (off < size) {
        ssize_t w = send(s, data + off, size - off, MSG_NOSIGNAL);
        if (w <= 0)
            break; // server already answered and closed
        off += (size_t)w;
    }
    shutdown(s, SHUT_WR);
    char buf[4096];
    while (recv(s, buf, sizeof(buf), 0) > 0) {
    }
    close(s);
    return 0;
}
