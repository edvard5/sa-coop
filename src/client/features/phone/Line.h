#pragma once
// One phone's line: who it calls, who rings it, whom it talks to. No engine, no network: what comes in goes through
// Receive, which says what to answer and what to tell the player. Header-only for its unit test.
#include <cstdint>

namespace coop::phone {

// the wire (G_PHONE)
enum Op : uint8_t { OP_RING = 1, OP_PICK_UP = 2, OP_DECLINE = 3, OP_BUSY = 4, OP_HANG_UP = 5, OP_SPEAKER = 6 };

enum class State : uint8_t { Idle, Calling, Ringing, Talking };
enum class Event : uint8_t { None, Rings, Started, Declined, Busy, NoAnswer, Missed, Ended };

constexpr uint8_t kNobody = 0xFF;
constexpr uint64_t kRingMs = 20000;
constexpr uint64_t kRingStopMs = 25000;  // the rung phone waits for its caller's word a little longer

struct Result {
    Event event = Event::None;
    uint8_t who = kNobody;  // whom it is about, and whom `send` goes to
    uint8_t send = 0;       // the op to send (0: nothing)
};

class Line {
public:
    State Now() const { return m_state; }
    uint8_t Who() const { return m_who; }
    uint64_t Since() const { return m_since; }

    bool Dial(uint8_t who, uint64_t now) {
        if (m_state != State::Idle || who == kNobody) return false;
        Set(State::Calling, who, now);
        return true;
    }
    bool PickUp(uint64_t now) {
        if (m_state != State::Ringing) return false;
        Set(State::Talking, m_who, now);
        return true;
    }
    // we end it, whatever it is: the op that tells the other one (0: the line was idle)
    uint8_t Drop(bool busy = false) {
        uint8_t op = m_state == State::Idle ? 0 : m_state != State::Ringing ? OP_HANG_UP : busy ? OP_BUSY : OP_DECLINE;
        Clear();
        return op;
    }

    Result Receive(uint8_t op, uint8_t from, bool busy, uint64_t now) {
        bool theirs = m_state != State::Idle && m_who == from;
        switch (op) {
            case OP_RING:
                if (theirs && m_state == State::Calling) {  // both called at once: that is a yes from both
                    Set(State::Talking, from, now);
                    return {Event::Started, from, OP_PICK_UP};
                }
                if (theirs && m_state == State::Talking) return {Event::None, from, OP_PICK_UP};  // its game lost the call
                if (theirs) return {};
                if (busy || m_state != State::Idle) return {Event::None, from, OP_BUSY};
                Set(State::Ringing, from, now);
                return {Event::Rings, from, 0};
            case OP_PICK_UP:
                if (theirs && m_state == State::Calling) {
                    Set(State::Talking, from, now);
                    return {Event::Started, from, 0};
                }
                if (theirs) return {};
                return {Event::None, from, OP_HANG_UP};  // we gave up before its yes came
            case OP_DECLINE:
            case OP_BUSY:
                if (!theirs || m_state == State::Ringing) return {};
                if (m_state == State::Talking) return Over(Event::Ended);
                return Over(op == OP_BUSY ? Event::Busy : Event::Declined);
            case OP_HANG_UP:
                // not while calling: it is the end of our last call, on its way as we dialled again
                if (!theirs || m_state == State::Calling) return {};
                return Over(m_state == State::Ringing ? Event::Missed : Event::Ended);
        }
        return {};
    }

    Result Tick(uint64_t now) {
        if (m_state == State::Calling && now - m_since >= kRingMs) {
            Result r = Over(Event::NoAnswer);
            r.send = OP_HANG_UP;
            return r;
        }
        if (m_state == State::Ringing && now - m_since >= kRingStopMs) {
            // a caller that takes an answer to its last ring for one to this would talk to nobody: it is told
            Result r = Over(Event::Missed);
            r.send = OP_DECLINE;
            return r;
        }
        return {};
    }
    Result Left(uint8_t who) {
        if (m_state == State::Idle || m_who != who) return {};
        return Over(m_state == State::Ringing ? Event::Missed : Event::Ended);
    }

private:
    void Set(State s, uint8_t who, uint64_t now) { m_state = s, m_who = who, m_since = now; }
    void Clear() { Set(State::Idle, kNobody, 0); }
    Result Over(Event e) {
        Result r{e, m_who, 0};
        Clear();
        return r;
    }

    State m_state = State::Idle;
    uint8_t m_who = kNobody;
    uint64_t m_since = 0;
};

}  // namespace coop::phone
