#include <catch2/catch_test_macros.hpp>

#include <boost/asio/buffer.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/write.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <string>
#include <thread>

#include "slic3r/Utils/ExitGate.hpp"
#include "slic3r/Utils/Http.hpp"

using namespace Slic3r;
using namespace std::chrono_literals;

TEST_CASE("A closed exit gate refuses background work", "[ExitGate]")
{
    ExitGate gate;
    {
        const ExitGate::Pass pass(gate);
        CHECK(bool(pass));
    }
    CHECK(gate.close(0ms));
    const ExitGate::Pass late(gate);
    CHECK_FALSE(bool(late));
}

TEST_CASE("Closing the exit gate waits for the background work inside", "[ExitGate]")
{
    ExitGate           gate;
    std::promise<void> entered;
    std::atomic<bool>  finished{false};
    std::thread        worker([&] {
        const ExitGate::Pass pass(gate);
        entered.set_value();
        std::this_thread::sleep_for(100ms);
        finished = true;
    });
    entered.get_future().wait();
    const bool left_in_time = gate.close(30s);
    const bool was_finished = finished;
    worker.join();
    CHECK(left_in_time);
    CHECK(was_finished);
}

TEST_CASE("Closing the exit gate reports background work that does not end in time", "[ExitGate]")
{
    ExitGate             gate;
    const ExitGate::Pass pass(gate);
    CHECK_FALSE(gate.close(10ms));
}

// Hidden, because it closes the program's gate, and no later test in the same process would get its answers.
TEST_CASE("An answer that arrives while the program exits is not delivered", "[.][ExitGate][Http]")
{
    using boost::asio::ip::tcp;
    boost::asio::io_context io;
    tcp::acceptor           acceptor(io, tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0));
    std::promise<void>      asked, answer;
    std::thread             server([&] {
        tcp::socket               socket(io);
        boost::system::error_code error;
        acceptor.accept(socket, error);
        char request[4096];
        socket.read_some(boost::asio::buffer(request), error);
        asked.set_value();
        answer.get_future().wait();
        const std::string reply = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";
        boost::asio::write(socket, boost::asio::buffer(reply), error);
    });
    std::atomic<int> calls{0};
    {
        auto http = Http::get("http://127.0.0.1:" + std::to_string(acceptor.local_endpoint().port()) + "/");
        http.on_complete([&](std::string, unsigned) { ++calls; })
            .on_error([&](std::string, std::string, unsigned) { ++calls; })
            .perform();
    }
    asked.get_future().wait();
    const bool closed = ExitGate::program().close(10s);
    answer.set_value();
    server.join();
    std::this_thread::sleep_for(500ms);
    CHECK(closed);
    CHECK(calls == 0);
}
