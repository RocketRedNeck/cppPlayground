// Standard headers
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>

// A C++17 stand-in for C++20's std::osyncstream.
//
// Usage:  SyncOut{} << "VirtualBlink" << ++n << "\n";
//
// The temporary collects the whole statement into a private buffer and writes
// it to the target stream in one piece, under a shared lock, when it is
// destroyed at the end of the full-expression. Other threads' output can land
// before or after the line, but never inside it.
//
// Why not a std::ostream subclass that locks inside operator<<? Because the
// interleaving happens BETWEEN the << calls of one statement; a per-call lock
// is released between them, so the statement would still be split.
//
// Caveat: std::endl / std::flush flush the private buffer, not the target
// stream. The target is written (but not flushed) when the statement ends.
class SyncOut
{
public:
    explicit SyncOut(std::ostream& os = std::cout)
        : os_(os)
    {}

    SyncOut(const SyncOut&) = delete;
    SyncOut& operator=(const SyncOut&) = delete;

    ~SyncOut()
    {
        std::lock_guard<std::mutex> lk(mutex());
        os_ << buf_.str();
    }

    template <typename T>
    SyncOut& operator<<(const T& value)
    {
        buf_ << value;
        return *this;
    }

    // Manipulators such as std::endl and std::hex are function templates,
    // which the template above cannot deduce; this overload accepts them.
    SyncOut& operator<<(std::ostream& (*manip)(std::ostream&))
    {
        buf_ << manip;
        return *this;
    }

private:
    // One lock shared by every SyncOut, whatever stream it targets.
    static std::mutex& mutex()
    {
        static std::mutex m;
        return m;
    }

    std::ostream& os_;
    std::ostringstream buf_;
};

// The leaf layer that brackets a timer's working life.
//
// Usage:  Managed<VirtualBlinky> vb(500);
//
// Because this class is always the most-derived type (it is final):
//   - its constructor BODY runs only after T and all of T's bases are fully
//     built, so signal_ready() can never release the worker too early;
//   - its destructor runs BEFORE T's destructor, so request_stop() always
//     happens while T is still fully alive (vptr intact, members valid).
// Leaf classes therefore need no start/stop calls of their own, and adding
// another level of derivation (Managed<MyBlinky>, MyBlinky : VirtualBlinky)
// stays correct automatically.
//
// If T's constructor throws, this constructor body never runs, so the worker
// is never released; the base destructor's request_stop() then wakes it from
// the start gate and it exits without ever calling tick().
template <typename T>
struct Managed final : T
{
    template <typename... Args>
    explicit Managed(Args&&... args)
        : T(std::forward<Args>(args)...)
    {
        T::signal_ready();
    }

    // This will mutate to a virtual destructor as needed
    ~Managed()
    {
        T::request_stop();
    }
};

struct VirtualTimer
{
    int interval_ms{0};
    std::atomic<bool> stop{false};
    bool ready{false};          // guarded by m; set by signal_ready()
    std::mutex m;               // held by the worker for the whole of tick()
    std::condition_variable cv; // start gate + early wake on shutdown
    std::thread worker;         // declared last: started after m/cv exist, joined before they die

protected:
    // Protected to document "base class only". This is a formality here: the
    // pure virtual tick() already makes VirtualTimer (and Managed<VirtualTimer>)
    // abstract, so neither could be constructed anyway.
    VirtualTimer(int interval_ms)
        : interval_ms(interval_ms)
    {
        // Start the blinking in a separate thread
        worker = std::thread([this]() {
            std::unique_lock<std::mutex> lk(this->m);

            // Start gate: park until the most-derived constructor has finished
            // (ready) or we are being torn down (stop). The predicate makes the
            // order irrelevant: if ready was already set before we got here,
            // we don't block at all. Including stop is what keeps a worker
            // that was never released from hanging the destructor's join().
            cv.wait(lk, [this] { return this->ready || this->stop.load(); });

            while (!this->stop)
            {
                // The following is a potential latent bug (race condition on vptr state)
                // without a clear indication that the derived ctor is done.
                // I.e., Calling a virtual function from a constructor
                // is undefined behavior (UB), but whle this thread is outside
                // the ctor context it is still subject to the race condition
                // so we have to guard the internal behaviors until AFTER the
                // derived ctor is complete.
                if (this->tick())
                {
                    // Releases m while parked; returns early if request_stop() notifies.
                    cv.wait_for(lk, std::chrono::milliseconds(this->interval_ms),
                                [this] { return this->stop.load(); });
                }
                else
                {
                    this->stop = true;
                }
            }
        });
    }

public:
    // Once this returns, any tick() in progress has finished and the worker
    // will not call tick() again.
    //
    // Order matters:
    //   1. Set stop FIRST, outside the lock. The worker checks it (in the
    //      wait_for predicate) right after each tick() and exits the loop,
    //      releasing m on its own. Taking the lock first instead can starve:
    //      with a short interval the worker holds m almost continuously and
    //      std::mutex is not fair, so we may never get in to set stop.
    //   2. Then acquire m as a barrier. We can only get it while the worker
    //      is parked or gone, so any tick() that started before step 1 has
    //      finished. Any later check of stop will see true.
    //   3. Notify so a parked worker wakes now rather than at its timeout.
    void request_stop()
    {
        stop = true;
        {
            std::lock_guard<std::mutex> lk(m);
        }
        cv.notify_all();
    }

    // Releases the start gate. Called by Managed<T> once the whole object
    // is built. Taking the lock first is safe here (unlike request_stop):
    // the worker is parked or not yet started, so it isn't holding m.
    void signal_ready()
    {
        {
            std::lock_guard<std::mutex> lk(m);
            ready = true;
        }
        cv.notify_all();
    }

    virtual ~VirtualTimer()
    {
        // NOTE: by the time this runs, the derived destructors have finished
        // and the vptr has been reset to VirtualTimer's. That is safe because:
        //   - normally, ~Managed<T> already called request_stop() while
        //     the vptr was still correct, so the worker won't tick again;
        //   - if construction failed, signal_ready() never ran, so the worker
        //     is still in the start gate and never calls tick() at all.
        // This call is then either a no-op or the one that releases the gate.
        request_stop();

        // NOTE: The call to joinable is not strictly necessary in all cases.
        // It has been added to keep the destruction safe against future changes
        // like adding a move or an early return that leaves worker empty
        if (worker.joinable())
        {
            worker.join();
        }
    }

    // Return `true` to keep ticking, `false` to stop the thread
    bool virtual tick() = 0;
};

struct VirtualBlinky : VirtualTimer
{
protected:
    // Protected so the only way to create one is Managed<VirtualBlinky> (or
    // Managed<SomethingDerivedFromVirtualBlinky>). A bare VirtualBlinky would
    // never be released from the start gate and would silently never tick.
    VirtualBlinky(int interval_ms)
        : VirtualTimer(interval_ms)
    {}

    // No start/stop calls here: Managed<VirtualBlinky> does both, at the
    // only points where they are safe.

public:
    bool tick() override
    {
        static int n{0};
        static bool on{ false };
        on = !on;
        SyncOut{} << "VirtualBlink_" << (on ? "ON_" : "off_") << ++n << "\n";

        // Just keep ticking, no autostop for this example
        return true;
    }
};

template <typename DerivedType, typename CrtpType = DerivedType>
struct Crtp
{
protected:
    Crtp() = default;
    // Protected and non-virtual: a CRTP base is never deleted through a base
    // pointer, and this makes trying to do so a compile error rather than UB.
    ~Crtp() = default;
    DerivedType& derived() { return static_cast<DerivedType&>(*this); }
    DerivedType const&& derived() const { return static_cast<DerivedType const&>(*this); }
};

template <typename Derived>
struct CrtpTimer : Crtp<Derived>
{
    int interval_ms{0};
    std::atomic<bool> stop{false};
    bool ready{false};          // guarded by m; set by signal_ready()
    std::mutex m;               // held by the worker for the whole of tick()
    std::condition_variable cv; // start gate + early wake on shutdown
    std::thread worker;         // declared last: started after m/cv exist, joined before they die

private:
    // Private + friend Derived: only the class named in the template argument
    // can construct this base. Unlike VirtualTimer this is NOT a formality
    // CrtpTimer isn't abstract, and protected would not be enough, because
    // Managed<T> derives from T and could call a protected constructor. This
    // rejects all three of these, each of which would otherwise compile:
    //   - CrtpTimer<CrtpBlinky> t(500);            // bare base, never ticks
    //   - Managed<CrtpTimer<CrtpBlinky>> t(500);   // derived() casts to a
    //   - struct Typo : CrtpTimer<CrtpBlinky> {};  // wrong template argument
    friend Derived;
    CrtpTimer(int interval_ms)
        : interval_ms(interval_ms)
    {
        // Start the blinking in a separate thread
        worker = std::thread([this]() {
            std::unique_lock<std::mutex> lk(this->m);

            // Start gate: same as VirtualTimer. Park until Derived is fully
            // built (ready) or we are being torn down (stop).
            cv.wait(lk, [this] { return this->ready || this->stop.load(); });

            while (!this->stop)
            {
                if (this->derived().tick())
                {
                    // Releases m while parked; returns early if request_stop() notifies.
                    cv.wait_for(lk, std::chrono::milliseconds(this->interval_ms),
                                [this] { return this->stop.load(); });
                }
                else
                {
                    this->stop = true;
                }
            }
        });
    }

public:
    // Once this returns, any tick() in progress has finished and the worker
    // will not call tick() again.
    //
    // Order matters:
    //   1. Set stop FIRST, outside the lock. The worker checks it (in the
    //      wait_for predicate) right after each tick() and exits the loop,
    //      releasing m on its own. Taking the lock first instead can starve:
    //      with a short interval the worker holds m almost continuously and
    //      std::mutex is not fair, so we may never get in to set stop.
    //   2. Then acquire m as a barrier. We can only get it while the worker
    //      is parked or gone, so any tick() that started before step 1 has
    //      finished. Any later check of stop will see true.
    //   3. Notify so a parked worker wakes now rather than at its timeout.
    void request_stop()
    {
        stop = true;
        {
            std::lock_guard<std::mutex> lk(m);
        }
        cv.notify_all();
    }

    // Releases the start gate. Called by Managed<T> once the whole object
    // is built. See VirtualTimer::signal_ready.
    void signal_ready()
    {
        {
            std::lock_guard<std::mutex> lk(m);
            ready = true;
        }
        cv.notify_all();
    }

protected:
    // Protected and non-virtual (the CRTP half of "a base destructor is either
    // public+virtual or protected+non-virtual"). Deleting a Managed<CrtpBlinky>
    // through a CrtpTimer<CrtpBlinky>* would skip ~Managed and ~CrtpBlinky
    // reintroducing the exact shutdown race Managed exists to prevent. This
    // turns that into a compile error. Managed, as a derived class, can still
    // call it. Making it virtual instead would add a vtable to every CRTP
    // timer, which is what CRTP is meant to avoid.
    ~CrtpTimer()
    {
        // Same reasoning as ~VirtualTimer: by now ~Managed<T> has already
        // stopped the worker while Derived was alive, or construction failed
        // and the worker never left the start gate. Without that, a late
        // derived().tick() would run on an already-destroyed Derived, and
        // with no vtable nothing would trap; it would just be silent UB.
        request_stop();

        // NOTE: The call to joinable is not strictly necessary in all cases.
        // It has been added to keep the destruction safe against future changes
        // like adding a move or an early return that leaves worker empty
        if (worker.joinable())
        {
            worker.join();
        }
    }
};

struct CrtpBlinky : CrtpTimer<CrtpBlinky>
{
protected:
    // Protected so the only way to create one is Managed<CrtpBlinky>.
    // See VirtualBlinky.
    CrtpBlinky(int interval_ms)
        : CrtpTimer(interval_ms)
    {}

    // No start/stop calls here: Managed<CrtpBlinky> does both.

public:
    // Public: CrtpTimer calls it through derived(), from outside this class.
    bool tick()
    {
        static int n{0};
        static bool on{ true };
        on = !on;
        SyncOut{} << "CrtpBlink_" << (on ? "ON_" : "off_") << ++n << "\n";

        // Just keep ticking, no autostop for this example
        return true;
    }        
};


int main()
{
    // Both the virtual and CRTP timer derivatives
    // require a carefully managed start/stop boundary
    // to ensure the internal tick() logic cannot
    // execute until contruction is completed and is
    // guaranteed stopped before the dtor can complete.
    // The `Managed` wrapper ensures that this happens
    // and the derived classes have protected constructors
    // to ensure they cannot be launched without this
    // wrapper.
    Managed<VirtualBlinky> vb(500);
    Managed<CrtpBlinky> cb(500);

    // ================================================================
    // Malformed uses, each rejected by the compiler
    // Uncomment any one line to see its error.
    // ================================================================

    // Leaf without the wrapper: protected leaf constructors.
    // (Would never be released from the start gate, so would never tick.)
    // DOES NOT COMPILE: VirtualBlinky bare_vb(500);
    // DOES NOT COMPILE: CrtpBlinky bare_cb(500);

    // Virtual base on its own or wrapped: abstract (pure virtual tick()).
    // The protected VirtualTimer constructor rejects the first one as well.
    // DOES NOT COMPILE: VirtualTimer bare_vt(500);
    // DOES NOT COMPILE: Managed<VirtualTimer> managed_vt(500);

    // CRTP base on its own: private constructor (friend Derived only).
    // DOES NOT COMPILE: CrtpTimer<CrtpBlinky> bare_ct(500);

    // CRTP base wrapped: private constructor. Without that, derived() would cast
    // to a CrtpBlinky that doesn't exist, and tick() would run on it: UB.
    // DOES NOT COMPILE: Managed<CrtpTimer<CrtpBlinky>> managed_ct(500);

    // Wrong CRTP template argument (copy-paste bug): private constructor.
    // Without that, derived() would cast a Typo to a CrtpBlinky: UB.
    // DOES NOT COMPILE: struct Typo : CrtpTimer<CrtpBlinky> { Typo() : CrtpTimer(500) {} void tick() {} } typo;

    // Owning a CRTP timer through its base: protected non-virtual destructors.
    // Without that, delete would skip ~Managed and ~CrtpBlinky: UB, and the
    // shutdown race Managed prevents would be back.
    // DOES NOT COMPILE: std::unique_ptr<CrtpTimer<CrtpBlinky>> owned_ct = std::make_unique<Managed<CrtpBlinky>>(500);
    // DOES NOT COMPILE: std::unique_ptr<Crtp<CrtpBlinky>> owned_crtp = std::make_unique<Managed<CrtpBlinky>>(500);

    // For contrast, this DOES compile and is correct: ~VirtualTimer is virtual,
    // so ~Managed<VirtualBlinky> is too, and request_stop() runs at the right
    // point. (Left commented out only so it doesn't add a third timer's output.)
    // COMPILES OK: std::unique_ptr<VirtualTimer> owned_vt = std::make_unique<Managed<VirtualBlinky>>(500);

    std::this_thread::sleep_for(std::chrono::seconds(5));
}