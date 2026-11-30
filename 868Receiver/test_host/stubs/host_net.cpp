/**
 * @file host_net.cpp
 * @brief Host stub of the sockets (see Network.h) and of gwsWriteBounded().
 */

#include "Network.h"
#include "GuardedSocket.h"
#include <deque>

static std::deque<std::shared_ptr<HostSocket>>& acceptQueue() {
    static std::deque<std::shared_ptr<HostSocket>> q;
    return q;
}
static std::vector<std::weak_ptr<HostSocket>>& liveSockets() {
    static std::vector<std::weak_ptr<HostSocket>> v;
    return v;
}

NetworkClient NetworkServer::accept() {
    auto& q = acceptQueue();
    if (q.empty()) return NetworkClient();
    NetworkClient c(q.front());
    q.pop_front();
    return c;
}

std::shared_ptr<HostSocket> hostNetQueue(const std::string& data) {
    auto s = std::make_shared<HostSocket>(data);
    acceptQueue().push_back(s);
    liveSockets().push_back(s);
    return s;
}

void hostNetReset() {
    acceptQueue().clear();
    liveSockets().clear();
}

/** Called by delay(): the bytes of a trickling socket arrive. */
void hostNetOnDelay(unsigned long ms) {
    for (auto& w : liveSockets()) {
        std::shared_ptr<HostSocket> s = w.lock();
        if (!s || !s->dripPerMs) continue;
        const size_t add = s->dripPerMs * (size_t)ms;
        s->visible = (s->in.size() - s->visible > add) ? s->visible + add : s->in.size();
    }
}

/** The bounded write of the firmware, without the waiting: everything goes into the socket. */
size_t gwsWriteBounded(NetworkClient& client, const uint8_t* data, size_t len, uint32_t, uint32_t) {
    return client.NetworkClient::write(data, len);   // non-virtual, like the firmware's helper
}
