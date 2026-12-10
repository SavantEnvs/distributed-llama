// Worker side of the root->worker wire protocol (src/nn/nn-network.cpp), driven the way
// runWorkerApp (src/app.cpp) drives it: the fuzz input is the byte stream a root node sends
// over the TCP connection. A socketpair stands in for the accepted socket (NnNetwork's public
// std::vector<NnSocket> constructor); a writer thread streams the input into the peer end and
// then half-closes it, so the worker sees EOF ("Socket closed") once the input is used up.
//
// Flow mirrored from runWorkerApp: readNet -> readNode -> NnNetExecution -> NnCpuDevice ->
// NnNetworkNodeSynchronizer -> NnExecutor -> NnWorkerWeightReader::read. The control-packet
// loop that follows is left out (it waits forever for the root by design).
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>
#include <sys/socket.h>
#include <unistd.h>

#include "nn/nn-cpu.hpp"
#include "nn/nn-network.hpp"
#include "nn/nn-quants.hpp"

extern "C" int LLVMFuzzerInitialize(int *, char ***) {
    initQuants();
    initSockets();
    // The worker writes ACKs back to the root; never die on a peer that has gone away.
    signal(SIGPIPE, SIG_IGN);
    return 0;
}

static void runWorker(NnNetwork *network) {
    NnWorkerConfigReader configReader(network);
    NnNetConfig netConfig = configReader.readNet();
    std::unique_ptr<NnNetConfig, void (*)(NnNetConfig *)> netConfigPtr(&netConfig, releaseNetConfig);
    NnNodeConfig nodeConfig = configReader.readNode();
    std::unique_ptr<NnNodeConfig, void (*)(NnNodeConfig *)> nodeConfigPtr(&nodeConfig, releaseNodeConfig);

    printNodeRequiredMemory(&netConfig, &nodeConfig);

    NnNetExecution execution(1, &netConfig);
    std::vector<NnExecutorDevice> devices;
    devices.push_back(NnExecutorDevice(new NnCpuDevice(&netConfig, &nodeConfig, &execution), -1, -1));
    NnNetworkNodeSynchronizer synchronizer(network, &execution, &netConfig, &nodeConfig);
    NnExecutor executor(&netConfig, &nodeConfig, &devices, &execution, &synchronizer, false);

    NnWorkerWeightReader weightReader(&executor, network);
    weightReader.read();
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
        perror("socketpair");
        abort();
    }
    const int rootFd = fds[0];

    std::thread writer([rootFd, data, size]() {
        size_t off = 0;
        while (off < size) {
            ssize_t w = send(rootFd, data + off, size - off, MSG_NOSIGNAL);
            if (w <= 0)
                break; // worker closed its end
            off += (size_t)w;
        }
        shutdown(rootFd, SHUT_WR);
    });

    {
        std::vector<NnSocket> sockets;
        sockets.emplace_back(fds[1]);
        NnNetwork network(&sockets); // owns fds[1] from here on, closes it on destruction
        try {
            runWorker(&network);
        } catch (const std::exception &e) {
            // Same outcome as runWorkerApp's catch blocks: the connection is dropped.
        }
    }

    writer.join();
    close(rootFd);
    return 0;
}
