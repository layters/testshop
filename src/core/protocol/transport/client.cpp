#include "client.hpp"

#include "../../tools/logger.hpp"
#include "../../version.hpp" // NEROSHOP_DHT_VERSION
#include "../rpc/protobuf.hpp"

#include <cstring> // memset
#include <cassert>

#include <nlohmann/json.hpp>

namespace neroshop {

Client::Client() : sockfd(-1), socket_type(SocketType::Socket_TCP) {
    create();
}

//-----------------------------------------------------------------------------

Client::Client(sockets::Handle sockfd, struct sockaddr_in client_addr) : socket_type(SocketType::Socket_TCP) {
    this->sockfd = sockfd;
    this->addr = client_addr;
    accepted = true;
}

//-----------------------------------------------------------------------------

Client::~Client() {
    if(sockfd > 0) {
        shutdown();
        close();
        sockfd = -1;
    }
}

//-----------------------------------------------------------------------------

void Client::create() {
    #if (defined(__gnu_linux__) || defined(_WIN32) || defined(__APPLE__)) && defined(NEROSHOP_USE_SYSTEM_SOCKETS)
    if(sockfd > 0) return; // socket must be -1 before a new one can be created (if socket is not null then it means it was never closed)
	sockfd = sockets::socket(AF_INET, (socket_type == SocketType::Socket_UDP) ? SOCK_DGRAM : SOCK_STREAM, 0);
	if(sockfd < 0) {
		neroshop::log_error("::socket: failed to create a socket");
	}    
	// Set to non-blocking
	/*int flags = fcntl(sockfd, F_GETFL, 0);
    flags |= O_NONBLOCK;
    fcntl(sockfd, F_SETFL, flags);*/
    
    // Set timeout for recv
    struct timeval timeout;
    timeout.tv_sec = 5;
    timeout.tv_usec = 0;

    if (sockets::setsockopt(sockfd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0) {
        perror("setsockopt failed");
    }
    #endif
}

//-----------------------------------------------------------------------------

bool Client::connect(uint16_t port, std::string address) {
    // Clear the address structure
    memset(&this->addr, 0, sizeof(this->addr));
    
    // Set up hints for getaddrinfo
    struct addrinfo hints = {};
    hints.ai_family = AF_UNSPEC; // Use IPv4 or IPv6
    hints.ai_socktype = (socket_type == SocketType::Socket_UDP) ? SOCK_DGRAM : SOCK_STREAM;
    
    // Get address info for the server
    struct addrinfo* result;
    int status = getaddrinfo(address.c_str(), std::to_string(port).c_str(), &hints, &result);
    if (status != 0) {
        std::cerr << "getaddrinfo error: " << gai_strerror(status) << std::endl;
        return false;
    }    

    for (struct addrinfo* p = result; p != NULL; p = p->ai_next) {
        if (sockets::connect(sockfd, p->ai_addr, p->ai_addrlen) < 0) {
            perror("connect failed");
            continue;
        }
        freeaddrinfo(result);
        std::lock_guard<std::mutex> lock(mutex);
        inbox.clear();
        awaiting_reply = false;
        late_values.clear();
        connection_lost = false;
        return true;  // Return true immediately after a successful connection
    }

    freeaddrinfo(result);

    if (sockfd < 0) {
        std::cerr << "Could not connect to server" << std::endl;
        close();
        return false;
    }        
    return false;  // Return false if no successful connection was made
    //------------------------------------------------------------------
    /*#if defined(__gnu_linux__) && defined(NEROSHOP_USE_SYSTEM_SOCKETS)
	struct hostent * host = gethostbyname(address.c_str()); // gethostbyname only supports IPv4 addresses, while getaddrinfo is a newer function that can handle both IPv4 and IPv6 addresses.
	if(host == nullptr) {
		std::cerr << "No host to connect to" << std::endl;
	}
	//struct sockaddr_in6 // IPv6	
	memset(&this->addr, 0, sizeof(struct sockaddr_in));
    this->addr.sin_family = AF_INET;
    memcpy(&this->addr.sin_addr.s_addr, host->h_addr, host->h_length);
    this->addr.sin_port = htons(port);
	// connect to a server	
	if(::connect(sockfd, (struct sockaddr *)(&this->addr), sizeof(this->addr)) < 0) {
		std::cerr << "Could not connect to server" << std::endl; // port is closed
		close(); // kill socket // https://linux.die.net/man/3/connect => Application Usage
		return false;
	}
	return true;    
    #endif
    return false;*/
}

//-----------------------------------------------------------------------------

void Client::write(const std::string& text) {
    #if (defined(__gnu_linux__) || defined(_WIN32) || defined(__APPLE__)) && defined(NEROSHOP_USE_SYSTEM_SOCKETS)
	ssize_t write_result = sockets::write(sockfd, text.c_str(), text.length());
	if(write_result < 0) { // -1 = error
		std::cerr << "Could not write to server" << std::endl;
	}    
    #endif
}

//-----------------------------------------------------------------------------

std::string Client::read()
{
    #if (defined(__gnu_linux__) || defined(_WIN32) || defined(__APPLE__)) && defined(NEROSHOP_USE_SYSTEM_SOCKETS)
    char buffer[1024];
	memset(buffer, 0, 1024); // clear buffer (fills buffer with 0's) before reading into buffer//bzero(buffer, 1024); // bzero is deprecated
	ssize_t read_result = sockets::read(sockfd, buffer, 1023);
	if(read_result < 0) {
		std::cerr << "Could not read from server" << std::endl;	
	}
	return static_cast<std::string>(buffer);    
    #endif
    return "";
}

//-----------------------------------------------------------------------------

void Client::send(const std::vector<uint8_t>& message) {
    assert(socket_type == SocketType::Socket_TCP && "Socket is not TCP");
    // ::send - instead of sending to a specific destination like sendto, send on SOCK_STREAM (TCP) socket sends the data to the connected socket, and returns the number of bytes sent.
    int flags = 0;
    #ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL; // report a closed connection as an error instead of dying from SIGPIPE
    #endif
    size_t total_sent = 0;
    while (total_sent < message.size()) {
        ssize_t sent_bytes = sockets::send(sockfd, message.data() + total_sent, message.size() - total_sent, flags);
        if (sent_bytes < 0) {
            if (errno == EINTR) continue;
            perror("send");
            connection_lost = true;
            return;
        }
        total_sent += sent_bytes;
    }
}

//-----------------------------------------------------------------------------

void Client::send_to(const std::vector<uint8_t>& message, const struct sockaddr_in& dest_addr) {
    assert(socket_type == SocketType::Socket_UDP && "Socket is not UDP");
    // ::sendto()
    ssize_t sent_bytes = sockets::sendto(sockfd, message.data(), message.size(), 0, (struct sockaddr*)&dest_addr, sizeof(dest_addr));
    if (sent_bytes < 0) {
        perror("sendto");
    }    
}

//-----------------------------------------------------------------------------

ssize_t Client::receive(std::vector<uint8_t>& message, int timeout_ms) {
    assert(socket_type == SocketType::Socket_TCP && "Socket is not TCP");

    message.clear(); // clear the message vector before receiving new data
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    std::vector<uint8_t> buffer(4096);
    // keep reading from the socket until the entire message is received
    while (!connection_lost) {
        size_t size = get_message_size(inbox);
        if (size == SIZE_MAX) {
            neroshop::log_error("Client::receive: invalid data from server");
            connection_lost = true;
            break;
        }
        if (size != 0 && inbox.size() >= size) {
            message.assign(inbox.begin(), inbox.begin() + size);
            inbox.erase(inbox.begin(), inbox.begin() + size); // what follows belongs to the next message
            return size;
        }
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        int ready = sockets::wait(sockfd, POLLIN, (remaining > 0) ? static_cast<int>(remaining) : 0);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) break; // timed out: a partial message stays in the inbox
        ssize_t recv_bytes = sockets::recv(sockfd, buffer.data(), buffer.size(), 0);
        if (recv_bytes <= 0) {
            if (recv_bytes < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
            if (!accepted) neroshop::log_error("Client::receive: connection to server lost");
            connection_lost = true;
            break;
        }
        inbox.insert(inbox.end(), buffer.begin(), buffer.begin() + recv_bytes);
    }
    return -1;
}

//-----------------------------------------------------------------------------

ssize_t Client::receive_from(std::vector<uint8_t>& message, const struct sockaddr_in& addr) {
    assert(socket_type == SocketType::Socket_UDP && "Socket is not UDP");
    
    const int BUFFER_SIZE = 4096;
    
    std::vector<uint8_t> buffer(BUFFER_SIZE);
    // addr must be constructed first before passing as arg
    socklen_t addr_len = static_cast<socklen_t>(sizeof(addr));
    ssize_t recv_bytes = sockets::recvfrom(sockfd, buffer.data(), BUFFER_SIZE, 0, (struct sockaddr*)&addr, &addr_len);
    if (recv_bytes == -1) {
        perror("recvfrom");
        return recv_bytes;
    }
    if (recv_bytes > 0) {
        message.assign(buffer.data(), buffer.data() + recv_bytes);
    }
    return recv_bytes;
}

//-----------------------------------------------------------------------------

void Client::request(const std::string& method, const std::vector<std::pair<std::string, std::string>>& args, std::vector<uint8_t>& reply, int busy_timeout_ms, int timeout_ms) {
    reply.clear();
    #if defined(NEROSHOP_USE_PROTOBUF)
    std::lock_guard<std::mutex> lock(mutex);
    if (connection_lost) return;

    std::vector<uint8_t> response;
    // Asked for the same again: the daemon still works on it, so only go on waiting
    const bool is_repeated = awaiting_reply && method == last_method && args == last_args;
    // Never have two requests in flight: an older daemon reads two that are queued as one.
    // So first take the late answer to a request that timed out. Nobody waits for it anymore.
    if (awaiting_reply && !is_repeated) {
        if (receive(response, busy_timeout_ms) < 0) return;
        awaiting_reply = false;
        if (last_method == "get") keep_late_value(last_args.front().second, response);
    }

    if (!is_repeated) {
        neroshop::Query query;
        query.set_version(NEROSHOP_DHT_VERSION);
        query.set_query(method);
        query.set_tid(std::to_string(++last_tid));
        for (const auto& [name, value] : args) {
            (*query.mutable_args())[name] = value;
        }
        last_method = method;
        last_args = args;

        neroshop::DhtMessage msg;
        *msg.mutable_query() = query;

        // Serialize to bytes
        std::vector<uint8_t> packed_data(msg.ByteSizeLong());
        msg.SerializeToArray(packed_data.data(), packed_data.size());

        // Send the message
        send(packed_data);
    }

    // Receive response
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (receive(response, (remaining > 0) ? static_cast<int>(remaining) : 0) < 0) {
            awaiting_reply = !connection_lost;
            return;
        }
        awaiting_reply = false;

        // Parse the response
        neroshop::DhtMessage resp_msg;
        if (!resp_msg.ParseFromArray(response.data(), static_cast<int>(response.size()))) return;
        // Older daemons can omit the tid. There is only one request in flight.
        const auto& tid = resp_msg.has_error() ? resp_msg.error().tid() : resp_msg.response().tid();
        if (!tid.empty() && tid != std::to_string(last_tid)) continue;
        reply = response;
        return;
    }
    #endif
}

//-----------------------------------------------------------------------------

// The daemon does not keep what it gets from other nodes, so a value that took longer than the timeout
// would never arrive, no matter how often it is asked for
void Client::keep_late_value(const std::string& key, const std::vector<uint8_t>& response) {
    #if defined(NEROSHOP_USE_PROTOBUF)
    neroshop::DhtMessage message;
    if (response.size() > 1000000 || !message.ParseFromArray(response.data(), static_cast<int>(response.size())) || message.has_error()) return;
    const auto& data = message.response().response().data();
    const auto it = data.find("value");
    if (it == data.end()) return;
    if (late_values.size() >= 100) late_values.clear();
    late_values[key] = it->second;
    #endif
}

//-----------------------------------------------------------------------------

std::string Client::take_late_value(const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex);
    const auto it = late_values.find(key);
    if (it == late_values.end()) return "";
    const std::string value = std::move(it->second);
    late_values.erase(it);
    return value;
}

//-----------------------------------------------------------------------------

void Client::put(const std::string& key, const std::string& value, std::vector<uint8_t>& reply) {
    request("put", {{"key", key}, {"value", value}}, reply, 60000);
}

//-----------------------------------------------------------------------------

void Client::put(const std::string& key, const std::string& value, std::vector<uint8_t>& reply, int timeout_ms) {
    request("put", {{"key", key}, {"value", value}}, reply, timeout_ms, timeout_ms);
}

//-----------------------------------------------------------------------------

void Client::get(const std::string& key, std::vector<uint8_t>& reply) {
    request("get", {{"key", key}}, reply, 5000);
}

//-----------------------------------------------------------------------------

void Client::get_local(const std::string& key, std::vector<uint8_t>& reply) {
    request("get", {{"key", key}, {"local", "1"}}, reply, 5000);
}

//-----------------------------------------------------------------------------

void Client::get(const std::string& key, std::vector<uint8_t>& reply, int timeout_ms) {
    request("get", {{"key", key}}, reply, timeout_ms, timeout_ms);
}

//-----------------------------------------------------------------------------

void Client::set(const std::string& key, const std::string& value, std::vector<uint8_t>& reply) {
    request("set", {{"key", key}, {"value", value}}, reply, 60000);
}

//-----------------------------------------------------------------------------

void Client::remove(const std::string& key, std::vector<uint8_t>& reply) {
    request("remove", {{"key", key}}, reply, 60000);
}

//-----------------------------------------------------------------------------

void Client::clear(std::vector<uint8_t>& reply) {
    request("clear", {}, reply, 60000);
}

//-----------------------------------------------------------------------------

//-----------------------------------------------------------------------------

void Client::close() {
	sockets::close(sockfd);
    #ifdef __APPLE__
    sockfd = -1; // A later create() must open a fresh socket after a failed connect().
    #endif
}

//-----------------------------------------------------------------------------

void Client::shutdown() {
    ::shutdown(sockfd, SHUT_RDWR); // SHUT_RD, SHUT_WR, SHUT_RDWR
}

//-----------------------------------------------------------------------------

void Client::disconnect() { // if only shutdown() is called, the client socket will still be alive which is why we must call close() as well
	shutdown();
	close();
}

//-----------------------------------------------------------------------------

bool Client::reconnect(uint16_t port, std::string address) { // kill socket first before attempting to re-connect
    close();
    return connect(port, address);
}

//-----------------------------------------------------------------------------

neroshop::Client * Client::get_main_client() {
    static neroshop::Client client_obj {};
    return &client_obj;
}

//-----------------------------------------------------------------------------

sockets::Handle Client::get_socket() const {
    return sockfd;
}

//-----------------------------------------------------------------------------

int Client::get_max_buffer_recv_size() const {
    int max_buffer_size;
    socklen_t bufferSizeLen = sizeof(max_buffer_size);
    if (sockets::getsockopt(sockfd, SOL_SOCKET, SO_RCVBUF, &max_buffer_size, &bufferSizeLen) == 0) {
        // `max_buffer_size` contains the maximum receive buffer size
        std::cout << "Maximum receive buffer size: " << max_buffer_size << " bytes" << std::endl;
    } else {
        perror("getsockopt"); // Failed to retrieve the maximum receive buffer size
        return -1; // Return an error value indicating failure
    }
    return max_buffer_size;
}

//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------

bool Client::is_connected() const { // https://stackoverflow.com/a/4142038 // can only work when close() is called
    return (sockfd != -1) && !connection_lost;
}

//-----------------------------------------------------------------------------

}
