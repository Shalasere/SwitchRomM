#include "catch.hpp"
#include "romm/queue_policy.hpp"

TEST_CASE("canEnqueueGame blocks active queue") {
    std::vector<romm::QueueItem> queue;
    std::vector<romm::QueueItem> history;
    romm::Game g;
    g.id = "1";
    queue.push_back(romm::QueueItem{g, romm::QueueState::Pending, ""});
    romm::Game attempt;
    attempt.id = "1";
    REQUIRE_FALSE(romm::canEnqueueGame(queue, history, attempt));
}

TEST_CASE("canEnqueueGame blocks history this session") {
    std::vector<romm::QueueItem> queue;
    std::vector<romm::QueueItem> history;
    romm::Game g;
    g.id = "2";
    history.push_back(romm::QueueItem{g, romm::QueueState::Completed, ""});
    romm::Game attempt;
    attempt.id = "2";
    REQUIRE_FALSE(romm::canEnqueueGame(queue, history, attempt));
}

TEST_CASE("canEnqueueGame allows failed history") {
    std::vector<romm::QueueItem> queue;
    std::vector<romm::QueueItem> history;
    romm::Game g;
    g.id = "3";
    history.push_back(romm::QueueItem{g, romm::QueueState::Failed, "net"});
    romm::Game attempt;
    attempt.id = "3";
    REQUIRE(romm::canEnqueueGame(queue, history, attempt));
}

TEST_CASE("canEnqueueGame allows new id") {
    std::vector<romm::QueueItem> queue;
    std::vector<romm::QueueItem> history;
    romm::Game attempt;
    attempt.id = "fresh";
    REQUIRE(romm::canEnqueueGame(queue, history, attempt));
}
