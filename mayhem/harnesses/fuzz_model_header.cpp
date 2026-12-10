// Model file (.m) header and graph construction, mirroring the start of runInferenceApp
// (src/app.cpp): loadLlmMagic -> resolveLlmModel -> loadLlmHeader (Llama and Qwen3.5 key/value
// headers, src/graphs/*-graph.cpp) -> printHeader -> buildGraph (net/node config building and the
// nn-core slicing helpers) -> NnNetExecution + NnCpuDevice + NnExecutor over the built config.
// Single node, one batch, maxSeqLen 16 and F_32 sync, as `dllama inference --max-seq-len 16`
// with the CPU backend would use. Weight loading (loadGraph) is not exercised: it mmaps the
// rest of the file as weights.
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>

#include "graphs/graph.hpp"
#include "nn/nn-cpu.hpp"
#include "nn/nn-quants.hpp"
#include "tmpfile.hpp"

extern "C" int LLVMFuzzerInitialize(int *, char ***) {
    initQuants();
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    ScratchFile file(data, size);
    try {
        const int magic = loadLlmMagic(file.path.c_str());
        const LlmModel &model = resolveLlmModel(magic);
        std::unique_ptr<LlmHeader> header = loadLlmHeader(model, magic, file.path.c_str(), 16, F_32);
        if (header->weightType == F_Q40)
            header->syncType = F_Q80; // the only sync type runInferenceApp accepts for Q40 weights
        model.printHeader(header.get());

        std::unique_ptr<LlmGraph> graph = model.buildGraph(header.get(), 1, 1);
        NnNodeConfig *rootNodeConfig = &graph->nodeConfigs[0];
        printNodeRequiredMemory(&graph->netConfig, rootNodeConfig);

        NnNetExecution execution(1, &graph->netConfig);
        std::vector<NnExecutorDevice> devices;
        devices.push_back(NnExecutorDevice(new NnCpuDevice(&graph->netConfig, rootNodeConfig, &execution), -1, -1));
        NnFakeNodeSynchronizer synchronizer;
        NnExecutor executor(&graph->netConfig, rootNodeConfig, &devices, &execution, &synchronizer, false);
        (void)executor;
    } catch (const std::exception &) {
        // dllama prints the error and exits.
    }
    return 0;
}
