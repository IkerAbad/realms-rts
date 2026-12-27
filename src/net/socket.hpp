#pragma once

// Own TCP sockets, without dependencies (POSIX or Winsock). Everything is non-blocking: the
// game loop calls pump() and waits at most as long as it asks wait() to. Messages
// travel in frames: u32 length in little-endian + bytes. This layer knows nothing about the
// simulation; the turn protocol is in game/lockstep.

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace realms::net {

// System descriptor; the concrete type (int or SOCKET) stays in socket.cpp.
class Socket {
public:
    using Handle = std::int64_t;
    static constexpr Handle kInvalid = -1;

    Socket() = default;
    explicit Socket(Handle h) noexcept : h_(h) {}
    Socket(Socket&& o) noexcept : h_(o.h_) { o.h_ = kInvalid; }
    Socket& operator=(Socket&& o) noexcept;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() { close(); }

    void close() noexcept;
    [[nodiscard]] Handle handle() const noexcept { return h_; }
    [[nodiscard]] bool valid() const noexcept { return h_ != kInvalid; }

private:
    Handle h_ = kInvalid;
};

// Connection with frames. send() only queues; pump() sends what the system accepts and reads
// whatever has arrived. An error or the other side closing leaves it closed with the reason.
class Connection {
public:
    Connection(Socket socket, std::uint32_t max_frame_bytes);

    // Starts connecting without waiting: pump() completes the connection when the other side accepts
    // (connecting() stops being true) or closes it with the reason if it refuses. Whatever
    // is sent before goes out on connecting.
    static std::expected<Connection, std::string> start_connect(std::string_view host, std::uint16_t port,
                                                                std::uint32_t max_frame_bytes);

    void send(std::span<const std::uint8_t> frame);
    // False if the connection is closed (by an error, by the other side or by close()).
    bool pump();
    // Next complete frame received, if any.
    std::optional<std::vector<std::uint8_t>> receive();
    void close(std::string reason);

    [[nodiscard]] bool open() const noexcept { return socket_.valid(); }
    [[nodiscard]] bool sending() const noexcept { return sent_ < out_.size(); }
    [[nodiscard]] bool connecting() const noexcept { return connecting_; }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    [[nodiscard]] Socket::Handle handle() const noexcept { return socket_.handle(); }

private:
    bool finish_connect();

    Socket socket_;
    std::uint32_t max_frame_;
    bool connecting_ = false;
    std::vector<std::uint8_t> in_;
    std::vector<std::uint8_t> out_;
    std::size_t sent_ = 0;
    std::string error_;
};

class Listener {
public:
    // Listens on all interfaces. With port 0, the system picks a free one (tests).
    static std::expected<Listener, std::string> listen(std::uint16_t port);

    // A pending connection, if any (it does not wait).
    std::optional<Socket> accept();
    [[nodiscard]] std::uint16_t port() const noexcept { return port_; }
    [[nodiscard]] Socket::Handle handle() const noexcept { return socket_.handle(); }

private:
    Socket socket_;
    std::uint16_t port_ = 0;
};

// Waits up to timeout_ms for one of these descriptors to have something to read (or to
// write, if want_write). Returns earlier if something happens.
void wait(std::span<const Socket::Handle> read, std::span<const Socket::Handle> write, std::int32_t timeout_ms);

}  // namespace realms::net
