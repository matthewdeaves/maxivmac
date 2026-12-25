/*
	slirp_timers.h — the timer table behind libslirp's timer callbacks.

	libslirp asks the host to create timers (timer_new_opaque), arm them
	(timer_mod, with an expiry in MILLISECONDS on the clock whose value
	clock_get_ns() returns in NANOSECONDS) and free them.  It never fires
	them itself: the host must call slirp_handle_timer() when one is due.
	This table keeps the state; SlirpStack::poll() asks it for the due ones.
	No libslirp dependency, so it is unit-testable.
*/
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

class SlirpTimers
{
public:
	struct Timer
	{
		int id;				// SlirpTimerId, opaque here
		void *cbOpaque;
		int64_t expireMs = -1; // -1 = not armed
		uint64_t serial = 0;   // tells a new timer from a freed one at the same address
	};

	Timer *add(int id, void *cbOpaque)
	{
		timers_.push_back(std::make_unique<Timer>(Timer{id, cbOpaque, -1, ++lastSerial_}));
		return timers_.back().get();
	}
	void remove(Timer *t)
	{
		std::erase_if(timers_, [t](const auto &own) { return own.get() == t; });
	}
	static void arm(Timer *t, int64_t expireMs) { t->expireMs = expireMs; }

	// Number of armed timers.
	size_t armed() const
	{
		return size_t(std::count_if(timers_.begin(), timers_.end(),
									[](const auto &t) { return t->expireMs >= 0; }));
	}

	// Disarm and call fire(id, cbOpaque) for each timer due at `nowMs`.  The
	// callback may arm, add or remove timers.  Returns how many fired.
	template <class Fire>
	size_t fireDue(int64_t nowMs, Fire fire)
	{
		std::vector<uint64_t> snapshot;
		snapshot.reserve(timers_.size());
		for (const auto &own : timers_)
			snapshot.push_back(own->serial);
		size_t n = 0;
		for (uint64_t serial : snapshot)
		{
			// an earlier callback may have removed this timer
			const auto at = std::find_if(timers_.begin(), timers_.end(),
										 [serial](const auto &own) { return own->serial == serial; });
			if (at == timers_.end()) continue;
			Timer *t = at->get();
			if (t->expireMs < 0 || t->expireMs > nowMs) continue;
			t->expireMs = -1;
			fire(t->id, t->cbOpaque);
			n++;
		}
		return n;
	}

private:
	std::vector<std::unique_ptr<Timer>> timers_;
	uint64_t lastSerial_ = 0;
};
