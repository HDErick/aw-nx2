#pragma once
// The few places the two socket APIs differ, for the transports that use the
// host's UDP (lan.cpp, server.cpp).
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#ifdef MW2_SWITCH
#include <poll.h>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <vector>
#endif

namespace udp
{
#ifdef _WIN32
    using Socket = SOCKET;
    inline const Socket kNoSocket = INVALID_SOCKET;
    inline void CloseSocket(Socket s) { closesocket(s); }
    inline void MakeNonBlocking(Socket s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
    inline bool Startup() { WSADATA wsa; return WSAStartup(MAKEWORD(2, 2), &wsa) == 0; }
#else
    using Socket = int;
    inline const Socket kNoSocket = -1;
#ifndef MW2_SWITCH
    inline void CloseSocket(Socket s) { ::close(s); }
#endif
    inline void MakeNonBlocking(Socket s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
    inline bool Startup() { return true; }
#endif

#ifdef MW2_SWITCH
    // On the Switch each socket call is a synchronous request to Horizon's
    // socket service and waits for as long as that service does, which has
    // stalled for good with every socket on the console (a campaign at its
    // title screen stopped 278 s in, inside recvfrom). Two threads of the
    // pump's own make the calls, and the title's threads only meet its
    // queues: a stall costs the relay, not the game. The looks at the socket
    // the title made several times a frame, about a millisecond of a match's
    // main thread, go with them.
    namespace pump
    {
        struct Datagram
        {
            Socket socket = kNoSocket;
            bool close = false;   // close the socket, once what was queued before it is sent
            sockaddr_in address{};
            std::vector<uint8_t> bytes;
        };
        constexpr size_t kQueued = 1024;
        constexpr size_t kLargest = 64 * 1024;

        struct State
        {
            std::mutex lock;
            std::condition_variable sendWake, closedWake;
            std::deque<Datagram> outgoing;
            std::map<Socket, std::deque<Datagram>> incoming;   // the sockets watched
            uint64_t closesAsked = 0, closesDone = 0;
        };
        // Never destroyed: its threads are never joined, and one inside a
        // stalled service could not be.
        inline State& Get()
        {
            static State* state = new State;
            return *state;
        }

        inline void Sender(State& state)
        {
            for (;;)
            {
                Datagram datagram;
                {
                    std::unique_lock g(state.lock);
                    state.sendWake.wait(g, [&] { return !state.outgoing.empty(); });
                    datagram = std::move(state.outgoing.front());
                    state.outgoing.pop_front();
                }
                if (!datagram.close)
                {
                    ::sendto(datagram.socket, reinterpret_cast<const char*>(datagram.bytes.data()),
                             datagram.bytes.size(), 0, reinterpret_cast<const sockaddr*>(&datagram.address),
                             sizeof datagram.address);
                    continue;
                }
                ::close(datagram.socket);
                {
                    std::lock_guard g(state.lock);
                    state.closesDone++;
                }
                state.closedWake.notify_all();
            }
        }

        inline void Receiver(State& state)
        {
            std::vector<pollfd> watched;
            std::vector<uint8_t> bytes(kLargest);
            for (;;)
            {
                watched.clear();
                {
                    std::lock_guard g(state.lock);
                    for (const auto& entry : state.incoming) watched.push_back({ entry.first, POLLIN, 0 });
                }
                // A socket made while this waits is looked at after it; its
                // datagrams wait in the service meanwhile.
                if (watched.empty())
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                    continue;
                }
                const int ready = ::poll(watched.data(), nfds_t(watched.size()), 20);
                if (ready < 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
                if (ready <= 0) continue;
                for (const pollfd& entry : watched)
                {
                    if (!(entry.revents & POLLIN)) continue;
                    for (int taken = 0; taken < 64; taken++)
                    {
                        sockaddr_in from{};
                        socklen_t length = sizeof from;
                        const ssize_t got = ::recvfrom(entry.fd, reinterpret_cast<char*>(bytes.data()), bytes.size(),
                                                       0, reinterpret_cast<sockaddr*>(&from), &length);
                        if (got < 0) break;
                        std::lock_guard g(state.lock);
                        const auto it = state.incoming.find(entry.fd);
                        if (it == state.incoming.end()) break;
                        if (it->second.size() >= kQueued) it->second.pop_front();
                        Datagram& datagram = it->second.emplace_back();
                        datagram.socket = entry.fd;
                        datagram.address = from;
                        datagram.bytes.assign(bytes.begin(), bytes.begin() + got);
                    }
                }
            }
        }

        inline void Watch(Socket s)
        {
            State& state = Get();
            {
                std::lock_guard g(state.lock);
                state.incoming[s].clear();
            }
            static std::once_flag started;
            std::call_once(started, [&] {
                std::thread(Sender, std::ref(state)).detach();
                std::thread(Receiver, std::ref(state)).detach();
            });
        }
    }

    // Closed by the sender after what was queued for it, which a relay's Bye
    // has a tenth of a second to be.
    inline void CloseSocket(Socket s)
    {
        pump::State& state = pump::Get();
        std::unique_lock g(state.lock);
        state.incoming.erase(s);
        pump::Datagram& close = state.outgoing.emplace_back();
        close.socket = s;
        close.close = true;
        const uint64_t asked = ++state.closesAsked;
        state.sendWake.notify_one();
        state.closedWake.wait_for(g, std::chrono::milliseconds(100), [&] { return state.closesDone >= asked; });
    }

    // Queued for the sender; false when the queue is full.
    inline bool SendDatagram(Socket s, const void* data, size_t size, const sockaddr_in& to)
    {
        if (size > pump::kLargest) return false;
        pump::State& state = pump::Get();
        {
            std::lock_guard g(state.lock);
            if (state.outgoing.size() >= pump::kQueued) return false;
            pump::Datagram& datagram = state.outgoing.emplace_back();
            datagram.socket = s;
            datagram.address = to;
            datagram.bytes.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
        }
        state.sendWake.notify_one();
        return true;
    }

    // -1 when nothing is waiting.
    inline long ReceiveDatagram(Socket s, void* data, size_t size, sockaddr_in& from)
    {
        pump::State& state = pump::Get();
        std::lock_guard g(state.lock);
        const auto it = state.incoming.find(s);
        if (it == state.incoming.end() || it->second.empty()) return -1;
        const pump::Datagram& datagram = it->second.front();
        const size_t taken = datagram.bytes.size() < size ? datagram.bytes.size() : size;
        std::memcpy(data, datagram.bytes.data(), taken);
        from = datagram.address;
        it->second.pop_front();
        return long(taken);
    }
#else
    inline bool SendDatagram(Socket s, const void* data, size_t size, const sockaddr_in& to)
    {
        return ::sendto(s, static_cast<const char*>(data), int(size), 0,
                        reinterpret_cast<const sockaddr*>(&to), sizeof to) >= 0;
    }

    // -1 when nothing is waiting.
    inline long ReceiveDatagram(Socket s, void* data, size_t size, sockaddr_in& from)
    {
        socklen_t length = sizeof from;
        return long(::recvfrom(s, static_cast<char*>(data), int(size), 0,
                               reinterpret_cast<sockaddr*>(&from), &length));
    }
#endif

    // A non-blocking socket on `port` of every address; broadcasts allowed,
    // and the port shared with other copies when `shared`.
    inline Socket OpenSocket(uint16_t port, bool shared)
    {
        Socket s = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (s == kNoSocket) return kNoSocket;
        int on = 1;
        setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof on);
        if (shared) setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof on);
        MakeNonBlocking(s);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        address.sin_port = htons(port);
        if (::bind(s, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0)
        {
#ifdef MW2_SWITCH
            ::close(s);   // not the pump's yet
#else
            CloseSocket(s);
#endif
            return kNoSocket;
        }
#ifdef MW2_SWITCH
        pump::Watch(s);
#endif
        return s;
    }

    // A port of a copy's own, the first free one above `base`; `slot` is how
    // far above, 0 for the first copy on this machine to start.
    inline Socket OpenOwnSocket(uint16_t base, uint32_t& slot)
    {
        for (slot = 0; slot < 64; slot++)
            if (Socket s = OpenSocket(uint16_t(base + 1 + slot), false); s != kNoSocket) return s;
        return kNoSocket;
    }
}
