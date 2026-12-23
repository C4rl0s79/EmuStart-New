#include "es/cli/infra/game_window.hpp"

#include <boost/asio/buffer.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>

#include <tuple>

namespace es::cli::infra {

void retroarch_command(std::string_view command) {
    using boost::asio::ip::udp;
    boost::asio::io_context io;
    boost::system::error_code ec;
    udp::socket socket(io);
    if (!socket.open(udp::v4(), ec)) {
        std::ignore =
            socket.send_to(boost::asio::buffer(command.data(), command.size()),
                           udp::endpoint(boost::asio::ip::address_v4::loopback(), kRetroarchPort), 0, ec);
    }
}

}  // namespace es::cli::infra
