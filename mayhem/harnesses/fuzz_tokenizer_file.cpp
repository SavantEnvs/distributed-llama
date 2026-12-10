// Tokenizer file (.t) loader, src/tokenizer.cpp: Tokenizer::Tokenizer(path) parses the old
// (0x567123) and the key/value (0x567124) headers, the chat template, the EOS ids and the vocab.
// Then the loaded tokenizer is used the way dllama/dllama-api use it right after loading:
// printHeader, TokenizerChatStops, encode + decode of a fixed prompt, and the chat template
// generator on the file's own template.
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "tokenizer.hpp"
#include "tmpfile.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    ScratchFile file(data, size);
    try {
        Tokenizer tokenizer(file.path.c_str());
        tokenizer.printHeader();
        TokenizerChatStops stops(&tokenizer);

        char text[] = "Hello world! <|start_header_id|>user\n\xF0\x9F\x98\x83 1234";
        std::vector<int> tokens(strlen(text) + 3);
        int nTokens = 0;
        tokenizer.encode(text, tokens.data(), &nTokens, true, true);
        tokenizer.resetDecoder();
        for (int i = 0; i < nTokens; i++)
            (void)tokenizer.decode(tokens[i]);
        tokenizer.resetDecoder();

        if (tokenizer.chatTemplate != nullptr && stops.nStops > 0) {
            ChatTemplateGenerator generator(TEMPLATE_UNKNOWN, tokenizer.chatTemplate, stops.stops[0]);
            ChatItem items[2] = {{"system", "You are a bot."}, {"user", "Hi!"}};
            GeneratedChat chat = generator.generate(2, items, true);
            (void)chat;
        }
    } catch (const std::exception &) {
        // dllama prints the error and exits; nothing more happens.
    }
    return 0;
}
