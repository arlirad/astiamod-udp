#include <astia/api/aio.h>
#include <astia/di/context.hpp>
#include <astia/fs/file.hpp>
#include <astia/fs/ready.hpp>
#include <astia/mm/heap.hpp>
#include <astia/net/link.hpp>
#include <astia/net/registry.hpp>
#include <astia/net/route.hpp>

#include "../proto/udp.hpp"
#include "../socket.hpp"
#include "support/address_helper_host.hpp"

#include <cassert>
#include <coroutine>
#include <cstdlib>
#include <cstring>

namespace astia::core {
    /// The unit test drives tasks inline and never queues resumptions.
    bool schedule_resume(std::coroutine_handle<>, astia::u64) {
        return false;
    }

    void cancel_resume(std::coroutine_handle<>, astia::u64) {}
} // namespace astia::core

namespace astia::mm::heap {
    optional<u8*> alloc(usz bytes) {
        void* pointer = std::malloc(bytes == 0 ? 1 : bytes);
        if (pointer == nullptr)
            return optional<u8*>(error_t::enomem);

        return optional<u8*>(static_cast<u8*>(pointer));
    }

    optional<u8*> alloc_zeroed(usz bytes) {
        void* pointer = std::calloc(1, bytes == 0 ? 1 : bytes);
        if (pointer == nullptr)
            return optional<u8*>(error_t::enomem);

        return optional<u8*>(static_cast<u8*>(pointer));
    }

    void free(void* pointer) {
        std::free(pointer);
    }
} // namespace astia::mm::heap

namespace astia::io {
    void request_queue::service() {}
} // namespace astia::io

namespace astia::fs {
    file::~file() = default;

    long file::submit(io::request&) {
        return -ENOSYS;
    }

    void file::cancel(io::request&) {}

    long file::acquire_controlling_terminal(i32) {
        return -ENOTTY;
    }

    long file::size() const {
        return -ESPIPE;
    }

    u32 file::block_size() const {
        return 0;
    }

    u32 file::max_transfer() const {
        return 0;
    }

    file_mode file::mode() const {
        return file_mode(file_type::regular, default_file_permissions);
    }

    u64 file::inode() const {
        return 0;
    }

    u32 file::nlink() const {
        return 1;
    }

    uid_t file::uid() const {
        return {};
    }

    gid_t file::gid() const {
        return {};
    }

    long file::chmod(file_permissions) {
        return -ENOSYS;
    }

    long file::chown(uid_t, gid_t) {
        return -ENOSYS;
    }

    file_timestamps file::timestamps() const {
        return {};
    }

    u64 file::mtime_sec() const {
        return 0;
    }

    u64 file::mtime_nsec() const {
        return 0;
    }

    long file::touch(const file_timestamps&) {
        return -EROFS;
    }

    long file::accessed() {
        return 0;
    }

    void file::duplicate(u32) {}

    core::task<long> file::chmod_async(file_permissions) {
        co_return -ENOSYS;
    }

    core::task<long> file::chown_async(uid_t, gid_t) {
        co_return -ENOSYS;
    }

    core::task<long> file::touch_async(const file_timestamps&) {
        co_return -EROFS;
    }

    void file::close(u32) {}

    void notify_ready(file*) {}
} // namespace astia::fs

namespace {
    using astia::span;
    using astia::u16;
    using astia::u32;
    using astia::u8;

    struct fake_link final : astia::net::link {
        astia::net::address mac{};

        astia::net::link_kind kind() const override {
            return astia::net::link_kind::ethernet;
        }

        astia::net::hardware_type hardware() const override {
            return astia::net::hardware_type::ethernet;
        }

        const astia::net::address& local_address() const override {
            return mac;
        }

        astia::core::task<void> send(const astia::net::address&, astia::net::protocol_id,
                                     span<const u8>, astia::core::cltoken) override {
            co_return astia::error_t::enone;
        }

        void rx(astia::net::packet_view) override {}
    };

    astia::net::address address_of(const u8 bytes[4]) {
        return astia::net::address::from_address(astia::net::address_family::inet, bytes,
                                                 4);
    }

    astia_sockaddr sockaddr_of(const u8 bytes[4], u16 port) {
        astia_sockaddr result{};

        result.family  = AF_INET;
        result.len     = 8;
        result.data[0] = static_cast<u8>(port >> 8);
        result.data[1] = static_cast<u8>(port & 0xff);

        std::memcpy(&result.data[2], bytes, 4);

        return result;
    }

    u16 port_of(const astia_sockaddr& address) {
        return static_cast<u16>((static_cast<u16>(address.data[0]) << 8) |
                                address.data[1]);
    }

    bool addr_is(const astia_sockaddr& address, const u8 bytes[4]) {
        return address.family == AF_INET && address.len == 8 &&
               std::memcmp(&address.data[2], bytes, 4) == 0;
    }
} // namespace

int main() {
    auto& registry = *astia::di::current().resolve<astia::net::registry>();

    astia::net::clear_routes();

    const u8 mac_bytes[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};

    fake_link link;

    link.mac = astia::net::address::from_packet(mac_bytes, sizeof mac_bytes);

    astia::net::netdev device{"rtl8139", nullptr};

    device.set_name("eth0");
    device.set_kind(astia::net::link_kind::ethernet);

    assert(registry.register_device(device));
    assert(device.attach(astia::mm::shptr<astia::net::link>::borrowed(&link)));

    const u8 local_bytes[4]   = {192, 168, 0, 77};
    const u8 gateway_bytes[4] = {192, 168, 0, 1};
    const u8 any_bytes[4]     = {0, 0, 0, 0};
    const u8 remote_bytes[4]  = {8, 8, 8, 8};
    const u8 pinned_bytes[4]  = {10, 0, 0, 5};

    assert(link.assign_address(astia::net::protocol_id::ipv4,
                               span<const u8>(local_bytes, sizeof local_bytes), 24));

    const u32 index = registry.index_of(device);

    assert(index != 0);

    astia::net::route table{};

    table.index              = index;
    table.destination_length = 0;
    table.destination        = address_of(any_bytes);
    table.gateway            = address_of(gateway_bytes);

    assert(astia::net::add_route(table));

    astia::udp::udp_protocol protocol{};
    const astia_sockaddr     peer = sockaddr_of(remote_bytes, 53);

    // Unbound, unconnected sockets have no local address to report.
    auto unbound = astia::udp::make_socket(protocol);

    assert(unbound);

    auto unbound_ops = unbound->as_dgram_sock();

    assert(unbound_ops.has_value);

    astia_sockaddr reported{};

    assert(unbound_ops->local_address(reported) == -EINVAL);

    unbound = {};

    // Connecting an unbound socket auto-binds an ephemeral port and selects
    // the route source as the local address, matching Linux getsockname().
    auto connected = astia::udp::make_socket(protocol);

    assert(connected);

    auto connected_ops = connected->as_dgram_sock();

    assert(connected_ops.has_value);
    assert(connected_ops->connect(peer) == 0);

    reported = {};

    assert(connected_ops->local_address(reported) == 0);
    assert(addr_is(reported, local_bytes));
    assert(port_of(reported) != 0);

    // The address selected at connect time does not drift when the route goes
    // away, matching Linux's cached connected-socket source address.
    astia::net::clear_routes();

    reported = {};

    assert(connected_ops->local_address(reported) == 0);
    assert(addr_is(reported, local_bytes));
    assert(astia::net::add_route(table));

    connected = {};

    // An explicit wildcard bind behaves the same way after connect.
    auto wildcard = astia::udp::make_socket(protocol);

    assert(wildcard);

    auto wildcard_ops = wildcard->as_dgram_sock();

    assert(wildcard_ops.has_value);

    const astia_sockaddr wildcard_address = sockaddr_of(any_bytes, 4500);

    assert(wildcard_ops->bind(wildcard_address) == 0);
    assert(wildcard_ops->connect(peer) == 0);

    reported = {};

    assert(wildcard_ops->local_address(reported) == 0);
    assert(addr_is(reported, local_bytes));
    assert(port_of(reported) == 4500);

    wildcard = {};

    // An address-specific bind keeps its local address.
    auto pinned = astia::udp::make_socket(protocol);

    assert(pinned);

    auto pinned_ops = pinned->as_dgram_sock();

    assert(pinned_ops.has_value);

    const astia_sockaddr pinned_address = sockaddr_of(pinned_bytes, 4600);

    assert(pinned_ops->bind(pinned_address) == 0);
    assert(pinned_ops->connect(peer) == 0);

    reported = {};

    assert(pinned_ops->local_address(reported) == 0);
    assert(addr_is(reported, pinned_bytes));
    assert(port_of(reported) == 4600);

    pinned = {};

    astia::net::clear_routes();
    assert(registry.unregister_device(device));

    return 0;
}
