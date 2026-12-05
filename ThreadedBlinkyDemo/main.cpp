///==============================================================================
/// Periodic worker-thread timers: VirtualTimer and CrtpTimer
///==============================================================================
///
/// WHAT THEY DO
///   Each timer owns one worker thread. The thread calls the leaf class's
///   tick() every interval_ms until the timer is destroyed or tick() returns
///   false. Typical uses: blinking an LED, a heartbeat or watchdog kick,
///   polling a sensor or queue, periodic status output. Anything small that
///   should run on a fixed cadence alongside the main program.
///
/// THE PIECES
///   VirtualTimer / CrtpTimer   The engine: thread, start gate, cadence, stop.
///                              Two implementations of the same behavior.
///   VirtualBlinky / CrtpBlinky Example leaf classes. A leaf supplies only
///                              `bool tick()`: return true to keep going,
///                              false to stop the timer from inside.
///   Managed<Leaf>              The only way to create a timer. It is the
///                              most-derived class, so it starts the worker
///                              after the whole object is built and stops it
///                              before any of it is torn down.
///   SyncOut                    Writes one whole statement to a stream at a
///                              time, so output from several threads can't
///                              interleave mid-line.
///
/// LIFETIME GUARANTEES (provided by Managed + the start gate)
///   - tick() never runs before the leaf is fully constructed.
///   - tick() never runs after the leaf's destructor has begun.
///   - Destruction returns promptly; it doesn't wait out the interval.
///   - If a leaf constructor throws, the worker exits without ever ticking,
///     and nothing hangs.
///
/// USAGE RULES
///   - Create timers only as Managed<Leaf>(args...). Leaf constructors are
///     protected to enforce this.
///   - tick() runs with the timer's mutex held, so keep it short.
///   - signal_ready() and request_stop() can't be called from outside the
///     class hierarchy; Managed calls them. (Private + friend Managed in
///     VirtualTimer; protected in CrtpTimer, see the comments there.)
///   - To stop from inside tick(), return false. (A CRTP leaf can also call
///     request_stop() from tick(), since it's protected there; that is safe,
///     because request_stop() detects being called on the worker thread.)
///     Do NOT destroy the timer from tick(): the destructor would try to
///     join the calling thread.
///
/// VIRTUAL vs CRTP
///
///   Aspect                 | VirtualTimer               | CrtpTimer
///   -----------------------+----------------------------+-----------------------------
///   tick() dispatch        | Runtime, through the       | Compile time: a direct call,
///                          | vtable; usually not inlined| can be inlined
///   Per-object overhead    | One vptr (small next to    | None
///                          | the thread/mutex/cv)       |
///   Common base type       | Yes: hold any timer as     | No: each CrtpTimer<X> is a
///                          | std::unique_ptr<VirtualTimer>| distinct, unrelated type
///   Delete via base ptr    | Supported (virtual dtor)   | Compile error (protected
///                          |                            | non-virtual dtor), by design
///   Code generated         | One copy of the engine     | One copy per leaf type
///   Implementation can     | Yes (.cpp, stable ABI)     | No, must live in a header
///   be hidden              |                            |
///   Missing/misspelled     | Caught at the declaration  | Caught only when a timer is
///   tick()                 | (`override`)               | instantiated; a static_assert
///                          |                            | makes it one clear error
///   If the lifetime rules  | Usually a loud crash       | Silent undefined behavior
///   are broken anyway      | ("pure virtual call")      |
///   Guarding against       | Mostly free: an abstract   | Takes deliberate idioms:
///   misuse                 | base can't be constructed  | private ctor + friend Derived,
///                          |                            | protected non-virtual dtors
///   Readability            | Familiar to most C++ devs  | Idiom-heavy; needs explaining
///
/// WHICH TO CHOOSE
///   Virtual: when timers must be stored or passed around through one common
///   interface (containers of mixed timers, plugins, choosing the type at
///   runtime, library/ABI boundaries).
///   CRTP: when the concrete type is known at compile time and you want no
///   vtable and an inlinable tick(), e.g. embedded targets or a hot tick().
///   At a 500ms interval the dispatch cost is irrelevant. The choice is about
///   design (runtime flexibility vs static binding), not speed.
///==============================================================================

// Standard headers
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>
#include <type_traits>
#include <utility>

/// \brief A C++17 stand-in for C++20's std::osyncstream.
///
/// \details Usage:  SyncOut{} << "some string goes here" << std::endl;
///
/// The temporary collects the whole statement into a private buffer and writes
/// it to the target stream in one piece, under a shared lock, when it is
/// destroyed at the end of the full-expression. Other threads' output can land
/// before or after the line, but never inside it.
///
/// Why not a std::ostream subclass that locks inside operator<<? Because the
/// interleaving happens BETWEEN the << calls of one statement; a per-call lock
/// is released between them, so the statement would still be split.
///
/// <b>Caveat:</b> std::endl / std::flush flush the private buffer, not the target
/// stream. The target is written (but not flushed) when the statement ends.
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

/// \brief The leaf layer that brackets a timer's working life.
/// \details Usage:  Managed<VirtualBlinky> vb(500);
///
/// Because this class is always the most-derived type (it is final):
///   - its constructor BODY runs only after T and all of T's bases are fully
///     built, so signal_ready() can never release the worker too early;
///   - its destructor runs BEFORE T's destructor, so request_stop() always
///     happens while T is still fully alive (vptr intact, members valid).
/// Leaf classes therefore need no start/stop calls of their own, and adding
/// another level of derivation (Managed<MyBlinky>, MyBlinky : VirtualBlinky)
/// stays correct automatically.
///
/// If T's constructor throws, this constructor body never runs, so the worker
/// is never released; the base destructor's request_stop() then wakes it from
/// the start gate and it exits without ever calling tick().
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

/// @brief Virtual Timer base
/// @details Derived classes add their own `tick` override
/// to run a periodic behavior upon construction. The `tick` behavior is allowed
/// to access members without fear of race conditions around the
/// thread start/stop boundaries when the derived class is wrapped
/// in the \ref Managed template; this \ref Managed template ensures
/// that the ready signal is raised only at completion of the
/// constructor and signals stop as soon as destruction begins
/// (this ensures that the thread is stopped before the destructor
/// completes)
struct VirtualTimer
{
    int interval_ms{0};
    std::atomic<bool> stop{false};
    bool ready{false};          // guarded by m; set by signal_ready()
    std::mutex m;               // held by the worker for the whole of tick()
    std::condition_variable cv; // start gate + early wake on shutdown
    std::thread worker;         // declared last: started after m/cv exist, joined before they die

protected:
    /// \details Construction of a VirtualTimer starts a worker thread as soon
    /// as construction via the \ref Managed derived instance signals it is
    /// ready. The worker thread will call the user-defined tick() every interval
    /// until a stop is requested.
    ///
    /// \note This constructor is protected to document "base class only".
    /// This is a formality here: the pure virtual tick() already makes classes
    /// like VirtualTimer (and Managed<VirtualTimer>) abstract, so neither base could
    /// be constructed directly anyway.
    ///
    /// \param[in] interval_ms The tick interval in millis
    VirtualTimer(const int interval_ms)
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

private:
    /// \details Start/stop control is private, and Managed<T> is the only friend, so
    /// only Managed can open the start gate or stop the worker. Protected would
    /// NOT be enough: any intermediate class could then call signal_ready()
    /// from its own constructor and release the worker before a more-derived
    /// class is built -> pure virtual call. (Friending Managed exposes nothing
    /// else harmful: the constructor is protected anyway and
    /// Managed<VirtualTimer> is abstract.)
    template <typename> friend struct Managed;

    /// \brief Safe stop request from any thread, including the worker itself (from tick()).
    ///
    /// \details Safe stop request from any thread, including the worker itself (from tick()).
    /// From another thread: once this returns, any tick() in progress has
    /// finished and the worker will not call tick() again.
    /// From the worker (inside tick()): the current tick() finishes normally,
    /// and the worker exits right after it without waiting out the interval.
    ///
    /// Order matters:
    ///   1. Set stop FIRST, outside the lock. The worker checks it (in the
    ///      wait_for predicate) right after each tick() and exits the loop,
    ///      releasing m on its own. Taking the lock first instead can starve:
    ///      with a short interval the worker holds m almost continuously and
    ///      std::mutex is not fair, so we may never get in to set stop.
    ///   2. If we ARE the worker, stop here. We already hold m (tick() runs
    ///      under it), so locking it again would be UB; and there is nothing
    ///      to wait for or wake, since the very next thing the worker does is
    ///      check stop. Reading `worker` here is race-free: the worker only
    ///      runs tick() after passing the start gate, and the gate is opened
    ///      (under m) after the constructor has finished assigning `worker`.
    ///   3. Otherwise acquire m as a barrier. We can only get it while the
    ///      worker is parked or gone, so any tick() that started before step 1
    ///      has finished. Any later check of stop will see true.
    ///   4. Notify so a parked worker wakes now rather than at its timeout.
    void request_stop()
    {
        stop = true;
        if (std::this_thread::get_id() == worker.get_id())
        {
            return;
        }
        {
            std::lock_guard<std::mutex> lk(m);
        }
        cv.notify_all();
    }

    /// \brief Releases the start gate.
    /// \details Releases the start gate. Called by Managed<T> once the whole object
    /// is built. Taking the lock first is safe here (unlike request_stop):
    /// the worker is parked or not yet started, so it isn't holding m.
    void signal_ready()
    {
        {
            std::lock_guard<std::mutex> lk(m);
            ready = true;
        }
        cv.notify_all();
    }

public:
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

    /// \details The operation to perform at each timer tick event;
    /// derived classes must provide this; the derived behavior
    /// will begin as soon as the ctor is complete and repeat at
    /// the requested interval, within the timing limits of the underlying
    /// operating environment as handled by condition_variable wait semantics.
    ///
    /// \note the `tick` may access class members without race worry of
    /// race conditions when the derived timer is wrapped as a \ref Managed
    /// class (this is what keeps the access well ordered across the thread
    /// controlling the lifetime and the worker thread itself.)
    ///
    /// \return `true` to keep ticking, `false` to stop the thread
    bool virtual tick() = 0;
};

/// @brief Implementation of a timed "blink"
/// @details Implements the `tick` to be called on
/// the indicated interval that begins as soon as
/// the constructor completes
struct VirtualBlinky : VirtualTimer
{
protected:
    /// \details Construction of a VirtualTimer starts a worker thread as soon
    /// as construction via the \ref Managed derived instance signals it is
    /// ready. The worker thread will call the user-defined tick() every interval
    /// until a stop is requested.
    ///
    /// \note This constructor is protected so the only way to create one is
    /// via `Managed<VirtualBlinky>` (or `Managed<SomethingDerivedFromVirtualBlinky>`).
    /// A bare `VirtualBlinky` would never be released from the start gate and
    /// would silently never tick.
    ///
    /// \param[in] interval_ms The tick interval in millis
    VirtualBlinky(const int interval_ms)
        : VirtualTimer(interval_ms)
    {}

    // No start/stop calls here: Managed<VirtualBlinky> does both, at the
    // only points where they are safe.

public:
    /// \brief user-defined tick function
    /// \details VirtualTimer calls it via the usual virtual dispatch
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

/// @brief CRTP helper class
/// @tparam DerivedType The derived type as a the CRTP target
/// @tparam CrtpType Faciliate multi-level derivations with unique type as needed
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

/// Compile-time checks for what CrtpTimer<Derived> requires of Derived: a
/// public, no-argument `bool tick()`. (C++17 detection idiom; in C++20 this
/// would be a concept.)
///
/// Access is checked from here, outside Derived, so a private or protected
/// tick() counts as "not callable", exactly as it would be for CrtpTimer.
namespace crtp_detail
{
    // Is `t.tick()` a valid expression for a T& t?
    template <typename T, typename = void>
    struct has_callable_tick : std::false_type {};

    template <typename T>
    struct has_callable_tick<T, std::void_t<decltype(std::declval<T&>().tick())>>
        : std::true_type {};

    // ...and does it return exactly bool? (Only meaningful if callable.)
    template <typename T, typename = void>
    struct tick_returns_bool : std::false_type {};

    template <typename T>
    struct tick_returns_bool<T, std::void_t<decltype(std::declval<T&>().tick())>>
        : std::is_same<decltype(std::declval<T&>().tick()), bool> {};
}

/// @brief CRTP Timer base
/// @details Derived classes add their own `tick` "override"
/// to run a periodic behavior upon construction. The `tick` behavior is allowed
/// to access members without fear of race conditions around the
/// thread start/stop boundaries when the derived class is wrapped
/// in the \ref Managed template; this \ref Managed template ensures
/// that the ready signal is raised only at completion of the
/// constructor and signals stop as soon as destruction begins
/// (this ensures that the thread is stopped before the destructor
/// completes)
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
                if (this->call_tick())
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

    /// \brief The worker's only route to Derived::tick().
    ///
    /// \details The static_asserts turn a missing, misspelled, inaccessible or
    /// wrongly-typed tick() into one error that states the requirement and
    /// names Derived. The `if constexpr` keeps the real call out of the
    /// instantiation when it would be ill-formed, so the compiler doesn't
    /// ALSO report the raw "no member named 'tick'" error from inside the
    /// worker lambda.
    ///
    /// These checks live in a member function body, not the class body,
    /// because Derived is still incomplete when CrtpTimer<Derived> itself is
    /// instantiated (it's Derived's own base); by the time this body is
    /// instantiated, Derived is complete.
    bool call_tick()
    {
        constexpr bool callable = crtp_detail::has_callable_tick<Derived>::value;
        constexpr bool returns_bool = crtp_detail::tick_returns_bool<Derived>::value;

        static_assert(callable,
            "CrtpTimer<Derived>: Derived must declare a PUBLIC, no-argument "
            "`bool tick()` (missing, misspelled, private/protected, or takes "
            "arguments).");
        static_assert(!callable || returns_bool,
            "CrtpTimer<Derived>: Derived::tick() must return bool "
            "(true = keep ticking, false = stop).");

        if constexpr (callable && returns_bool)
        {
            return this->derived().tick();
        }
        else
        {
            return false;   // never runs: the program doesn't compile
        }
    }

protected:
    // Start/stop control is protected rather than private + friend Managed
    // (as in VirtualTimer). Friendship can't be limited to selected members:
    // friending Managed here would also open the private constructor to
    // Managed<CrtpTimer<X>>, reintroducing that UB. Protected still blocks all
    // outside callers, and Managed<T> reaches these as a derived class.
    //
    // What protected allows (as does `friend Derived`): the CRTP leaf, and
    // anything derived from it, can call these.
    //   - signal_ready() early is harmless here: derived() and tick() bind
    //     statically to Derived, whose members are already built by the time
    //     its constructor body runs.
    //   - request_stop() from inside tick() is also safe: it detects that it
    //     is running on the worker and skips the lock (see below).

    // Safe to call from any thread, including the worker itself (from tick()).
    //
    // From another thread: once this returns, any tick() in progress has
    // finished and the worker will not call tick() again.
    // From the worker (inside tick()): the current tick() finishes normally,
    // and the worker exits right after it without waiting out the interval.
    //
    // Order matters:
    //   1. Set stop FIRST, outside the lock. The worker checks it (in the
    //      wait_for predicate) right after each tick() and exits the loop,
    //      releasing m on its own. Taking the lock first instead can starve:
    //      with a short interval the worker holds m almost continuously and
    //      std::mutex is not fair, so we may never get in to set stop.
    //   2. If we ARE the worker, stop here. We already hold m (tick() runs
    //      under it), so locking it again would be UB; and there is nothing
    //      to wait for or wake, since the very next thing the worker does is
    //      check stop. Reading `worker` here is race-free: the worker only
    //      runs tick() after passing the start gate, and the gate is opened
    //      (under m) after the constructor has finished assigning `worker`.
    //   3. Otherwise acquire m as a barrier. We can only get it while the
    //      worker is parked or gone, so any tick() that started before step 1
    //      has finished. Any later check of stop will see true.
    //   4. Notify so a parked worker wakes now rather than at its timeout.
    void request_stop()
    {
        stop = true;
        if (std::this_thread::get_id() == worker.get_id())
        {
            return;
        }
        {
            std::lock_guard<std::mutex> lk(m);
        }
        cv.notify_all();
    }

    /// Releases the start gate. Called by Managed<T> once the whole object
    /// is built.
    void signal_ready()
    {
        {
            std::lock_guard<std::mutex> lk(m);
            ready = true;
        }
        cv.notify_all();
    }

protected:
    /// \details Protected and non-virtual (the CRTP half of "a base destructor is either
    /// public+virtual or protected+non-virtual"). Deleting a Managed<CrtpBlinky>
    /// through a CrtpTimer<CrtpBlinky>* would skip ~Managed and ~CrtpBlinky
    /// reintroducing the exact shutdown race Managed exists to prevent. This
    /// turns that into a compile error. Managed, as a derived class, can still
    /// call it. Making it virtual instead would add a vtable to every CRTP
    /// timer, which is what CRTP is meant to avoid.
    ~CrtpTimer()
    {
        // By now ~Managed<T> has already stopped the worker while Derived was
        // alive, or construction failed and the worker never left the start gate.
        // Without that, a late derived().tick() would run on an already-destroyed
        // Derived, and with no vtable nothing would trap; it would just be silent UB.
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
    /// Protected so the only way to create one is Managed<CrtpBlinky>.
    CrtpBlinky(int interval_ms)
        : CrtpTimer(interval_ms)
    {}

    // No start/stop calls here: Managed<CrtpBlinky> does both.

public:
    /// \brief user-defined tick function
    /// \details CrtpTimer calls it through derived(), from outside this class.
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
    // DOES NOT COMPILE: struct Typo : CrtpTimer<CrtpBlinky> { Typo() : CrtpTimer(500) {} bool tick() { return true; } } typo;

    // CRTP leaf without a usable `bool tick()`: CrtpTimer::call_tick()'s
    // static_asserts report ONE error stating the requirement, instead of a
    // raw "no member named 'tick'" from inside the worker lambda.
    // Missing/misspelled, private/protected, or taking arguments:
    // DOES NOT COMPILE: struct Tock : CrtpTimer<Tock> { Tock() : CrtpTimer(500) {} bool tock() { return true; } }; Managed<Tock> tock;
    // Wrong return type (void here; int etc. are rejected too):
    // DOES NOT COMPILE: struct VoidTick : CrtpTimer<VoidTick> { VoidTick() : CrtpTimer(500) {} void tick() {} }; Managed<VoidTick> void_tick;

    // Owning a CRTP timer through its base: protected non-virtual destructors.
    // Without that, delete would skip ~Managed and ~CrtpBlinky: UB, and the
    // shutdown race Managed prevents would be back.
    // DOES NOT COMPILE: std::unique_ptr<CrtpTimer<CrtpBlinky>> owned_ct = std::make_unique<Managed<CrtpBlinky>>(500);
    // DOES NOT COMPILE: std::unique_ptr<Crtp<CrtpBlinky>> owned_crtp = std::make_unique<Managed<CrtpBlinky>>(500);

    // Start/stop from outside: private (VirtualTimer) / protected (CrtpTimer).
    // DOES NOT COMPILE: vb.signal_ready();
    // DOES NOT COMPILE: vb.request_stop();
    // DOES NOT COMPILE: cb.signal_ready();
    // DOES NOT COMPILE: cb.request_stop();

    // An intermediate class opening the gate from its own constructor: private.
    // Without that, Managed<SomeLeaf> of a class derived from EarlyStart would
    // tick before SomeLeaf is built, a pure virtual call (verified: 0xC0000409).
    // DOES NOT COMPILE: struct EarlyStart : VirtualTimer { EarlyStart() : VirtualTimer(500) { signal_ready(); } };

    // Stopping from inside a virtual tick(): private, so a virtual leaf uses
    // `return false` instead. (The call itself would be safe now; it's
    // rejected only because Managed is the sole caller in VirtualTimer.)
    // DOES NOT COMPILE: struct SelfStop : VirtualTimer { SelfStop() : VirtualTimer(500) {} bool tick() override { request_stop(); return true; } };

    // CRTP gap, for contrast: start/stop are protected in CrtpTimer (see the
    // comment there for why not private + friend), so the CRTP leaf can call
    // them and these two DO compile, and both are safe.
    //   - Opening the gate from the leaf's own constructor body is harmless:
    //     the leaf's members are already built, and derived()/tick() bind
    //     statically to the leaf.
    // COMPILES OK: struct EarlyCrtp : CrtpTimer<EarlyCrtp> { EarlyCrtp() : CrtpTimer(500) { signal_ready(); } bool tick() { return true; } };
    //   - Stopping from inside tick() is also safe: request_stop() sees it is
    //     on the worker thread and only sets stop. This ticks once, then the
    //     worker exits. (Before request_stop() was worker-safe, this re-locked
    //     the worker's own mutex: UB, which MSVC turned into std::terminate.)
    // COMPILES OK: struct SelfStopCrtp : CrtpTimer<SelfStopCrtp> { SelfStopCrtp() : CrtpTimer(50) {} bool tick() { request_stop(); return true; } }; Managed<SelfStopCrtp> self_stop;

    // For contrast, this DOES compile and is correct: ~VirtualTimer is virtual,
    // so ~Managed<VirtualBlinky> is too, and request_stop() runs at the right
    // point. (Left commented out only so it doesn't add a third timer's output.)
    // COMPILES OK: std::unique_ptr<VirtualTimer> owned_vt = std::make_unique<Managed<VirtualBlinky>>(500);

    std::this_thread::sleep_for(std::chrono::seconds(5));
}