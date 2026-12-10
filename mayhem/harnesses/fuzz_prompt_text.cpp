// Prompt text through a fixed tokenizer (src/tokenizer.cpp): every prompt / chat message that
// dllama and dllama-api receive goes through ChatTemplateGenerator::generate, Tokenizer::encode
// (special-token matching, BPE merges), Tokenizer::decode (the streaming UTF-8 decoder) and the
// EosDetector. The tokenizer is a small valid .t file (byte vocab + merges + special tokens)
// written once at start-up in the 0x567124 layout of converter/tokenizer-writer.py; it is only
// read afterwards, and its decoder state is reset per input.
//
// Input layout: byte 0 selects the chat template type (1..5, ChatTemplateType), the rest is the
// user message text.
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "tokenizer.hpp"
#include "tmpfile.hpp"

static Tokenizer *gTokenizer = nullptr;

static void putInt(std::string &out, int v) { out.append(reinterpret_cast<const char *>(&v), sizeof(v)); }
static void putFloat(std::string &out, float v) { out.append(reinterpret_cast<const char *>(&v), sizeof(v)); }

static std::string buildTokenizerFile() {
    std::vector<std::string> vocab;
    for (int b = 0; b < 256; b++)
        vocab.push_back(std::string(1, (char)b));
    const char *merges[] = {"he", "ll", "llo", "hello", " w", "or", "ld", " world", "in", "ing", "th", "the",
        " the", "\xF0\x9F", "\xF0\x9F\x98", "\xF0\x9F\x98\x83", "\xC3\xA9", "12", "123", "!!"};
    for (const char *m : merges)
        vocab.push_back(m);
    const int regularVocabSize = (int)vocab.size();
    const char *specials[] = {"<|begin_of_text|>", "<|end_of_text|>", "<|start_header_id|>", "<|end_header_id|>",
        "<|eot_id|>", "<|im_start|>", "<|im_end|>", "<s>", "</s>"};
    for (const char *s : specials)
        vocab.push_back(s);
    const int bosId = regularVocabSize;
    const int eos1 = regularVocabSize + 4; // <|eot_id|>
    const int eos2 = regularVocabSize + 1; // <|end_of_text|>
    const std::string chatTemplate = "{% for m in messages %}<|start_header_id|>{{m.role}}<|end_header_id|>{% endfor %}";

    int maxLen = 0;
    for (const std::string &v : vocab)
        if ((int)v.size() > maxLen) maxLen = (int)v.size();

    std::string kv;
    putInt(kv, 0); putInt(kv, 1);                       // TOK_VERSION
    putInt(kv, 1); putInt(kv, (int)vocab.size());       // TOK_VOCAB_SIZE
    putInt(kv, 2); putInt(kv, maxLen);                  // MAX_TOKEN_LENGTH
    putInt(kv, 3); putInt(kv, bosId);                   // BOS_ID
    putInt(kv, 7); putInt(kv, (int)chatTemplate.size()); // CHAT_TEMPLATE
    putInt(kv, 9); putInt(kv, 2);                       // N_EOS_TOKENS
    putInt(kv, 10); putInt(kv, 1);                      // ADD_BOS
    putInt(kv, 11); putInt(kv, regularVocabSize);       // REGULAR_VOCAB_SIZE

    std::string out;
    putInt(out, 0x567124);
    putInt(out, (int)(kv.size() + 2 * sizeof(int)));
    out += kv;
    out += chatTemplate;
    putInt(out, eos1);
    putInt(out, eos2);
    for (size_t i = 0; i < vocab.size(); i++) {
        putFloat(out, i < 256 ? -1000.0f : (float)i);
        putInt(out, (int)vocab[i].size());
        out += vocab[i];
    }
    return out;
}

extern "C" int LLVMFuzzerInitialize(int *, char ***) {
    const std::string bytes = buildTokenizerFile();
    ScratchFile file(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size());
    gTokenizer = new Tokenizer(file.path.c_str());
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 1)
        return -1;
    Tokenizer *tokenizer = gTokenizer;
    tokenizer->resetDecoder();
    const ChatTemplateType type = (ChatTemplateType)(1 + data[0] % 5);
    // Prompts reach the tokenizer as C strings (encode takes char*), so text stops at a NUL.
    const std::string message(reinterpret_cast<const char *>(data + 1), size - 1);

    try {
        TokenizerChatStops stops(tokenizer);
        ChatTemplateGenerator generator(type, tokenizer->chatTemplate, stops.stops[0]);
        ChatItem items[2] = {{"system", "You are a bot."}, {"user", message.c_str()}};
        GeneratedChat chat = generator.generate(2, items, true);

        std::string prompt(chat.content, chat.length);
        std::vector<char> buf(prompt.c_str(), prompt.c_str() + strlen(prompt.c_str()) + 1);
        std::vector<int> tokens(buf.size() + 3);
        int nTokens = 0;
        tokenizer->encode(buf.data(), tokens.data(), &nTokens, true, true);

        EosDetector detector(tokenizer->eosTokenIds.size(), tokenizer->eosTokenIds.data(), stops.stops,
            (int)stops.maxStopLength, (int)stops.maxStopLength);
        for (int i = 0; i < nTokens; i++) {
            char *piece = tokenizer->decode(tokens[i]);
            if (detector.append(tokens[i], piece) != MAYBE_EOS) {
                (void)detector.getDelta();
                detector.reset();
            }
        }
    } catch (const std::exception &) {
    }
    tokenizer->resetDecoder();
    return 0;
}
