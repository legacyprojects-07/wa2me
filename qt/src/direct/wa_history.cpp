#include "wa_history.h"

#include <algorithm>
#include <map>

#include "inflate.h"
#include "media_crypto.h"

namespace wa {
namespace history {

bool decryptPayload(const Bytes &encryptedBlob, const Bytes &mediaKey,
                    Bytes &historySyncBytes, std::string &error) {
    historySyncBytes.clear();
    Bytes plaintext;
    if (!media::decryptBlob(encryptedBlob, mediaKey, media::MediaHistory, plaintext,
                            error)) {
        return false;
    }
    if (!binary::inflateZlib(plaintext, historySyncBytes)) {
        error = "history payload is not zlib-compressed (inflate failed)";
        historySyncBytes.clear();
        return false;
    }
    return true;
}

bool parse(const Bytes &historySyncBytes, SyncData &out, std::string &error) {
    out = SyncData();
    waproto::HistorySync sync;
    if (!waproto::decodeHistorySync(historySyncBytes, sync)) {
        error = "HistorySync protobuf did not parse";
        return false;
    }
    out.syncType = sync.syncType;
    out.chunkOrder = sync.chunkOrder;
    out.progress = sync.progress;

    for (size_t i = 0; i < sync.conversations.size(); ++i) {
        const waproto::HistoryConversation &conv = sync.conversations[i];
        Chat chat;
        chat.jid = conv.id;
        chat.name = conv.name;
        chat.unreadCount = conv.unreadCount;
        chat.lastMessageTimestamp = conv.conversationTimestamp;
        chat.messages = conv.messages;
        out.chats.push_back(chat);

        // Baileys also registers every conversation as a contact.
        Contact c;
        c.jid = conv.id;
        c.pushname = conv.name;
        if (!c.jid.empty()) out.contacts.push_back(c);
    }

    // PUSH_NAME chunks carry the address-book names.
    for (size_t i = 0; i < sync.pushnames.size(); ++i) {
        const waproto::HistoryPushname &pn = sync.pushnames[i];
        if (pn.id.empty()) continue;
        bool merged = false;
        for (size_t j = 0; j < out.contacts.size(); ++j) {
            Contact &c = out.contacts[j];
            if (c.jid == pn.id) {
                c.pushname = pn.pushname;
                merged = true;
                break;
            }
        }
        if (!merged) {
            Contact c;
            c.jid = pn.id;
            c.pushname = pn.pushname;
            out.contacts.push_back(c);
        }
    }

    // Chat names for direct chats come from the pushname list.
    for (size_t i = 0; i < out.chats.size(); ++i) {
        Chat &chat = out.chats[i];
        if (!chat.name.empty()) continue;
        for (size_t j = 0; j < out.contacts.size(); ++j) {
            const Contact &c = out.contacts[j];
            if (c.jid == chat.jid) {
                chat.name = c.pushname;
                break;
            }
        }
    }
    return true;
}

bool decode(const Bytes &encryptedBlob, const Bytes &mediaKey, SyncData &out,
            std::string &error) {
    Bytes proto;
    if (!decryptPayload(encryptedBlob, mediaKey, proto, error)) return false;
    return parse(proto, out, error);
}

void SyncData::merge(const SyncData &other) {
    if (other.progress) progress = other.progress;
    if (other.syncType) syncType = other.syncType;
    if (other.chunkOrder) chunkOrder = other.chunkOrder;

    for (size_t i = 0; i < other.chats.size(); ++i) {
        const Chat &incoming = other.chats[i];
        size_t chatIndex = 0;
        for (; chatIndex < chats.size(); ++chatIndex)
            if (chats[chatIndex].jid == incoming.jid) break;
        if (chatIndex == chats.size()) {
            chats.push_back(incoming);
            continue;
        }
        Chat &chat = chats[chatIndex];
        if (!incoming.name.empty()) chat.name = incoming.name;
        if (incoming.unreadCount) chat.unreadCount = incoming.unreadCount;
        if (incoming.lastMessageTimestamp)
            chat.lastMessageTimestamp = incoming.lastMessageTimestamp;
        // Append the chunk's messages, skipping ids we already have.
        for (size_t j = 0; j < incoming.messages.size(); ++j) {
            const waproto::WebMessageInfo &m = incoming.messages[j];
            bool dup = false;
            for (size_t k = 0; k < chat.messages.size(); ++k) {
                if (chat.messages[k].key.id == m.key.id) {
                    dup = true;
                    break;
                }
            }
            if (!dup) chat.messages.push_back(m);
        }
    }

    for (size_t i = 0; i < other.contacts.size(); ++i) {
        const Contact &c = other.contacts[i];
        size_t j = 0;
        for (; j < contacts.size(); ++j)
            if (contacts[j].jid == c.jid) break;
        if (j == contacts.size())
            contacts.push_back(c);
        else if (!c.pushname.empty())
            contacts[j].pushname = c.pushname;
    }

    // PUSH_NAME chunks arrive after the conversations, so re-apply contact
    // names to any chat that is still nameless.
    for (size_t i = 0; i < chats.size(); ++i) {
        Chat &chat = chats[i];
        if (!chat.name.empty()) continue;
        for (size_t j = 0; j < contacts.size(); ++j) {
            const Contact &c = contacts[j];
            if (c.jid == chat.jid) {
                chat.name = c.pushname;
                break;
            }
        }
    }
}

size_t SyncData::messageCount() const {
    size_t n = 0;
    for (size_t i = 0; i < chats.size(); ++i) n += chats[i].messages.size();
    return n;
}

} // namespace history
} // namespace wa
