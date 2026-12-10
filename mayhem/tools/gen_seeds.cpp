// Seed generator for the worker-protocol and model-header targets (not built by build.sh; run
// once by hand to produce the committed seeds):
//   clang++ -std=c++11 -Isrc -Imayhem/harnesses <force-includes> mayhem/tools/gen_seeds.cpp \
//       mayhem/out/libdllama.a -lpthread -o /tmp/gen_seeds && /tmp/gen_seeds <outdir>
// It writes a tiny Llama model header (<outdir>/model.m), builds the 2-node graph for it with
// upstream's own code, and records what NnRootConfigWriter + NnRootWeightLoader send to worker 1
// (<outdir>/worker.bin): the same bytes a real root would put on the wire.
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <sys/socket.h>
#include <unistd.h>

#include "graphs/graph.hpp"
#include "nn/nn-quants.hpp"

static void putInt(std::string &o, int v) { o.append((const char *)&v, sizeof(v)); }

static void writeFile(const std::string &path, const std::string &data) {
    FILE *f = fopen(path.c_str(), "wb");
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    std::string outDir = argv[1];
    initQuants();

    std::string kv;
    int pairs[][2] = {{0, 1}, {1, 0xABCD00}, {2, 64}, {3, 128}, {4, 1}, {5, 4}, {6, 2}, {9, 64}, {10, 16},
        {11, 1}, {12, 10000}, {13, 0}, {20, 5}};
    for (auto &p : pairs) { putInt(kv, p[0]); putInt(kv, p[1]); }
    std::string model;
    putInt(model, 0xA00ABCD);
    putInt(model, (int)(kv.size() + 2 * sizeof(int)));
    model += kv;
    model += std::string(4096, '\0');
    std::string modelPath = outDir + "/model.m";
    writeFile(modelPath, model);

    int magic = loadLlmMagic(modelPath.c_str());
    const LlmModel &m = resolveLlmModel(magic);
    std::unique_ptr<LlmHeader> header = loadLlmHeader(m, magic, modelPath.c_str(), 16, F_32);
    std::unique_ptr<LlmGraph> graph = m.buildGraph(header.get(), 2, 1);

    int fds[2];
    socketpair(AF_UNIX, SOCK_STREAM, 0, fds);
    // Pre-load the ACKs the "worker" would answer with: after net, after node, after weights.
    unsigned int ack = 23571114;
    for (int i = 0; i < 3; i++) write(fds[1], &ack, sizeof(ack));

    std::string captured;
    std::thread reader([&]() {
        char buf[4096];
        ssize_t r;
        while ((r = read(fds[1], buf, sizeof(buf))) > 0) captured.append(buf, r);
    });
    {
        std::vector<NnSocket> sockets;
        sockets.emplace_back(fds[0]);
        NnNetwork network(&sockets);
        NnRootConfigWriter writer(&network);
        writer.writeToWorkers(&graph->netConfig, graph->nodeConfigs);
        NnRootWeightLoader loader(nullptr, &network, 2);
        std::vector<float> norm(64, 1.0f);
        loader.writeWeight(1, "block_norm_0", 0, 0, norm.size() * sizeof(float), (NnByte *)norm.data());
        loader.writeWeight(1, "final_norm", 0, 0, norm.size() * sizeof(float), (NnByte *)norm.data());
        loader.finish();
        shutdown(fds[0], SHUT_WR);
    }
    reader.join();
    writeFile(outDir + "/worker.bin", captured);
    printf("worker.bin: %zu bytes\n", captured.size());
    return 0;
}
