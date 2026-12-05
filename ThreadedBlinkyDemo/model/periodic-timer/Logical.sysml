// =============================================================================
// Periodic Timer feature: logical architecture and design alternatives.
//
// The logical components say WHAT the feature is made of, independent of how
// tick is dispatched. The two design alternatives (virtual dispatch and CRTP
// static dispatch) are modeled as a variation of the timer; both are
// implemented, side by side, in ThreadedBlinkyDemo/main.cpp.
// =============================================================================
package PeriodicTimerLogical {
    doc /* Logical architecture of the Periodic Timer feature. */

    private import ScalarValues::*;
    private import ISQ::DurationValue;
    private import PeriodicTimerFeature::*;

    // -------------------------------------------------------------------------
    // Logical components
    // -------------------------------------------------------------------------
    abstract part def PeriodicTimer {
        doc
        /*
         * Runs a client's tick on a worker thread at a fixed interval.
         * Owns the worker, the start gate and the stop flag. Shutdown order:
         * set stop, pass through the mutex, notify, then join.
         */
        attribute interval : DurationValue;
        attribute stopRequested : Boolean {
            doc /* std::atomic<bool> stop */
        }

        port lifecycle : LifecyclePort;
        port tick : TickPort;

        part startGate : StartGate;
        part worker : WorkerThread;

        exhibit state lifecycleStates : PeriodicTimerBehavior::TimerLifecycle;
        perform action workerLoop : PeriodicTimerBehavior::WorkerLoop;
    }

    part def StartGate {
        doc
        /*
         * Holds the worker until the most-derived object is fully built.
         * A mutex + condition variable + "ready" flag; also opens on stop so a
         * failed construction never hangs.
         */
        attribute ready : Boolean;
        @CodeRef { file = "main.cpp"; symbol = "m, cv, ready, signal_ready()"; }
    }

    part def WorkerThread {
        doc /* The thread that runs the worker loop; always joined, never detached. */
        @CodeRef { file = "main.cpp"; symbol = "std::thread worker"; }
    }

    part def LifecycleGuard {
        doc
        /*
         * Final wrapper around the most-derived client. Its constructor body
         * sends ready (after everything is built); its destructor sends stop
         * (before anything is destroyed). Leaf and timer constructors are not
         * public, so this is the only way to create a task.
         */
        port lifecycle : ~LifecyclePort;
        @CodeRef { file = "main.cpp"; symbol = "Managed<T>"; }
    }

    abstract part def PeriodicClient {
        doc /* The work done each interval. Provides a public "bool tick()". */
        port tick : ~TickPort;
        port text : TextOutPort;
    }

    part def StatusBlinker :> PeriodicClient {
        doc /* Toggles the status indicator and logs each blink. */
        attribute isOn : Boolean;
        attribute blinkCount : Natural;
        @CodeRef { file = "main.cpp"; symbol = "VirtualBlinky, CrtpBlinky"; }
    }

    part def OutputSerializer {
        doc
        /*
         * Writes each complete line to the console under one lock, so lines
         * from different threads never interleave.
         */
        port lines : ~TextOutPort;
        @CodeRef { file = "main.cpp"; symbol = "SyncOut"; }
    }

    // -------------------------------------------------------------------------
    // Design alternatives for the timer
    // -------------------------------------------------------------------------
    part def VirtualDispatchTimer :> PeriodicTimer {
        doc
        /*
         * tick is a pure virtual function, called through the vtable.
         * Missing tick is caught by "override"; can be owned through a base
         * pointer (public virtual destructor).
         */
        @CodeRef { file = "main.cpp"; symbol = "VirtualTimer"; }
    }

    part def StaticDispatchTimer :> PeriodicTimer {
        doc
        /*
         * tick is found at compile time through CRTP (no vtable). A missing or
         * misnamed tick is reported by a static_assert; cannot be owned through
         * a base pointer (protected non-virtual destructor).
         */
        @CodeRef { file = "main.cpp"; symbol = "CrtpTimer<Derived>"; }
    }

    variation part def TimerDesign :> PeriodicTimer {
        doc /* The design choice the demo compares. */
        variant part virtualDispatch : VirtualDispatchTimer;
        variant part staticDispatch : StaticDispatchTimer;
    }

    // -------------------------------------------------------------------------
    // Assembly: one complete periodic task
    // -------------------------------------------------------------------------
    part def ManagedPeriodicTask {
        doc
        /*
         * A guard, a timer and a client wired together. In C++ these are one
         * object: Managed<Leaf>, where Leaf derives from a timer and provides tick.
         */
        part guard : LifecycleGuard;
        part timer : TimerDesign;
        part client : PeriodicClient;

        connect guard.lifecycle to timer.lifecycle;
        interface tickLink : TickInterface connect timer.tick to client.tick;

        satisfy PeriodicTimerRequirements::periodicInvocation by timer;
        satisfy PeriodicTimerRequirements::clientControlledStop by timer;
        satisfy PeriodicTimerRequirements::startAfterConstruction by guard;
        satisfy PeriodicTimerRequirements::stopBeforeDestruction by guard;
        satisfy PeriodicTimerRequirements::stopFromAnyThread by timer;
        satisfy PeriodicTimerRequirements::shutdownLatency by timer;
        satisfy PeriodicTimerRequirements::noDetachedThreads by timer.worker;
        satisfy PeriodicTimerRequirements::misuseFailsToCompile by guard;
        satisfy PeriodicTimerRequirements::languageStandard by timer;
    }

    // -------------------------------------------------------------------------
    // Views
    // -------------------------------------------------------------------------
    view logicalComponents : StandardViewDefinitions::GeneralView {
        doc /* Logical components, design alternatives and the task assembly. */
        expose PeriodicTimerLogical::*;
    }

    view taskInterconnection : StandardViewDefinitions::InterconnectionView {
        doc /* How the guard, timer and client of one task connect. */
        expose PeriodicTimerLogical::ManagedPeriodicTask::**;
    }
}
