// Standard headers
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <thread>

struct VirtualTimer
{
    int interval_ms{0};
    std::atomic<bool> stop{false};
    std::mutex m;               // held by the worker for the whole of tick()
    std::condition_variable cv; // wakes the worker early on shutdown
    std::thread worker;         // declared last: started after m/cv exist, joined before they die

    VirtualTimer(int interval_ms)
        : interval_ms(interval_ms)
    {
        // Start the blinking in a separate thread
        worker = std::thread([this]() {
            std::unique_lock<std::mutex> lk(this->m);
            while (!this->stop)
            {
                // The following is a latent bug (race condition on vptr state)!
                // Calling a virtual function from a constructor
                // is undefined behavior (UB).
                // The only reason this works some-of-the-time is
                // that the thread start often takes longer than
                // completing the construction out to the derived
                // class (in the main thread). If the main thread
                // running this constructor takes longer than the
                // thread to reach this line then this new thread
                // will crash.
                // See the CRTP version that will always work as
                // long as the CRTP does not depend on constructed
                // state within the worker until after the construction
                // is complete.
                this->tick();
                // Releases m while parked; returns early if request_stop() notifies.
                cv.wait_for(lk, std::chrono::milliseconds(this->interval_ms),
                            [this] { return this->stop.load(); });
            }
        });
    }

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

    virtual ~VirtualTimer()
    {
        // NOTE: by the time this runs, ~VirtualBlinky has already finished and
        // the vptr has been reset to VirtualTimer's. The destructor-side vptr
        // race is closed ONLY because the most-derived destructor calls
        // request_stop() while the vptr is still correct. If this base
        // destructor were the first to call it, the worker could wake from
        // wait_for after the vptr reset and make a pure virtual call.
        request_stop();

        // NOTE: The call to joinable is not strictly necessary in all cases.
        // It has been added to keep the destruction safe against future changes
        // like adding a move or an early return that leaves worker empty
        if (worker.joinable())
        {
            worker.join();
        }
    }

    void virtual tick() = 0;
};

struct VirtualBlinky : VirtualTimer
{
    VirtualBlinky(int interval_ms)
        : VirtualTimer(interval_ms)
    {}

    virtual ~VirtualBlinky()
    {
        // Must happen here, while the vptr still points at VirtualBlinky.
        request_stop();
    }

    void tick() override
    {
        static int n{0};
        std::cout << "VirtualBlink" << ++n << "\n";
    }
};

template <typename DerivedType, typename CrtpType = DerivedType>
struct Crtp
{
protected:
    Crtp() = default;
    DerivedType& derived() { return static_cast<DerivedType&>(*this); }
    DerivedType const&& derived() const { return static_cast<DerivedType const&>(*this); }
};

template <typename Derived>
struct CrtpTimer : Crtp<Derived>
{
    int interval_ms{0};
    std::atomic<bool> stop{false};
    std::mutex m;               // held by the worker for the whole of tick()
    std::condition_variable cv; // wakes the worker early on shutdown
    std::thread worker;         // declared last: started after m/cv exist, joined before they die

    CrtpTimer(int interval_ms)
        : interval_ms(interval_ms)
    {
        // Start the blinking in a separate thread
        worker = std::thread([this]() {
            std::unique_lock<std::mutex> lk(this->m);
            while (!this->stop)
            {
                this->derived().tick();
                // Releases m while parked; returns early if request_stop() notifies.
                cv.wait_for(lk, std::chrono::milliseconds(this->interval_ms),
                            [this] { return this->stop.load(); });
            }
        });
    }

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

    ~CrtpTimer()
    {
        // Same destruction-order rule as VirtualTimer: the window is closed
        // only because the most-derived destructor calls request_stop() while
        // Derived is still alive. If this base destructor were the first to
        // call it, a late derived().tick() could run on an already-destroyed
        // Derived. NOTE: with no vtable, nothing would trap; it would just be
        // silent UB.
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
    CrtpBlinky(int interval_ms)
        : CrtpTimer(interval_ms)    
    {}

    ~CrtpBlinky()
    {
        // Must happen here, while CrtpBlinky is still fully alive.
        request_stop();
    }

    void tick()
    {
        static int n{0};
        std::cout << "CrtpBlink" << ++n << "\n";
    }        
};


int main()
{
    VirtualBlinky vb(500);
    CrtpBlinky cb(500);

    std::this_thread::sleep_for(std::chrono::seconds(5));
}