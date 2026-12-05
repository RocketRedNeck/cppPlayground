// =============================================================================
// Periodic Timer feature: behavior.
//
//   TimerLifecycle     state machine of one timer         (State Transition view)
//   WorkerLoop         body of the worker thread          (Action Flow view)
//   StartupSequence    construction and start-gate order  (Sequence view)
//   ShutdownSequence   destruction and stop/join order    (Sequence view)
// =============================================================================
package PeriodicTimerBehavior {
    doc /* Behavior of the Periodic Timer feature. */

    private import ScalarValues::*;
    private import ISQ::DurationValue;
    private import PeriodicTimerFeature::*;
    private import PeriodicTimerLogical::*;

    // -------------------------------------------------------------------------
    // State machine
    // -------------------------------------------------------------------------
    state def TimerLifecycle {
        doc
        /*
         * Life of one timer, as seen by its worker thread. The worker exists
         * from the base constructor onward, but tick can only run in "ticking",
         * which is reachable only after ReadySignal.
         */
        attribute interval : DurationValue;
        attribute keepRunning : Boolean {
            doc /* Last value returned by tick. */
        }
        attribute stopRequested : Boolean {
            doc /* The atomic stop flag. */
        }

        entry; then gated;

        state gated {
            doc
            /*
             * Worker started by the base constructor; blocked on the start gate
             * while the rest of the object is built. tick is never called here.
             */
        }

        state ticking {
            doc /* tick runs with the timer mutex held. */
            do action callTick : CallTick;
        }

        state waiting {
            doc /* Waits one interval on the condition variable; the mutex is released while waiting. */
        }

        state stopped {
            doc /* Worker loop has exited. The owner's destructor joins the thread. */
        }

        // Managed<T> constructor body finished: open the gate.
        transition gateOpened first gated accept ReadySignal then ticking;
        // Construction failed (or owner destroyed early): leave without ever ticking.
        transition stoppedBeforeStart first gated accept StopRequest then stopped;
        // tick returned true and nobody asked to stop.
        transition keepGoing first ticking if keepRunning and not stopRequested then waiting;
        // tick returned false, or a stop arrived while tick was running.
        transition finished first ticking if not keepRunning or stopRequested then stopped;
        // wait_for timed out.
        transition intervalElapsed first waiting accept after interval then ticking;
        // request_stop() notified the condition variable.
        transition stoppedWhileWaiting first waiting accept StopRequest then stopped;
    }

    // -------------------------------------------------------------------------
    // Worker loop
    // -------------------------------------------------------------------------
    action def CallTick {
        doc /* Call the client's tick: virtual dispatch or CRTP static dispatch. */
        out keepRunning : Boolean;
    }

    action def WorkerLoop {
        doc /* The function run by the worker thread (the lambda started in the timer constructor). */
        in interval : DurationValue;
        attribute stopRequested : Boolean;

        // Steps
        action lockMutex {
            doc /* unique_lock lk(m) */
        }
        action awaitStartGate {
            doc /* cv.wait(lk, ready || stop) */
        }
        merge loopTop;
        decide checkStop {
            doc /* while (!stop) */
        }
        action callTick : CallTick;
        decide checkResult {
            doc /* if (tick()) ... else ... */
        }
        action waitInterval {
            doc /* cv.wait_for(lk, interval, stop): releases the mutex, wakes early on stop */
        }
        action setStop {
            doc /* stop = true (the client said it is finished) */
        }
        action exitLoop {
            doc /* Release the mutex; the thread function returns. */
        }

        // Control flow
        first start then lockMutex;
        first lockMutex then awaitStartGate;
        first awaitStartGate then loopTop;
        first loopTop then checkStop;
        succession first checkStop if stopRequested then exitLoop;
        succession first checkStop if stopRequested == false then callTick;
        first callTick then checkResult;
        succession first checkResult if callTick.keepRunning then waitInterval;
        succession first checkResult if callTick.keepRunning == false then setStop;
        first waitInterval then loopTop;
        first setStop then loopTop;
        first exitLoop then done;
    }

    // -------------------------------------------------------------------------
    // Startup sequence: why the first tick cannot see a partly built object
    // -------------------------------------------------------------------------
    occurrence def StartupSequence {
        doc
        /*
         * Constructing Managed<Leaf>. The leaf constructor builds its timer
         * base first, so the worker is running before the leaf's own members
         * exist. The start gate keeps the worker waiting until the Managed<T>
         * constructor body, which runs last, sends ready.
         */
        ref part owningFunction : PeriodicTimerUseCases::OwningFunction {
            event occurrence createSent;
        }
        ref part guard : LifecycleGuard {
            event occurrence createReceived;
            then event occurrence buildClientSent;
            then event occurrence readySent;
        }
        ref part client : PeriodicClient {
            event occurrence buildClientReceived;
            then event occurrence buildTimerSent;
            then event occurrence tickReceived;
            then event occurrence resultSent;
        }
        ref part timer : PeriodicTimer {
            event occurrence buildTimerReceived;
            then event occurrence launchSent;
            then event occurrence readyReceived;
            then event occurrence gateOpenSent;
        }
        ref part worker : WorkerThread {
            event occurrence launchReceived;
            then event occurrence gateOpenReceived;
            then event occurrence tickSent;
            then event occurrence resultReceived;
        }

        message createTask from owningFunction.createSent to guard.createReceived;
        then message constructClient from guard.buildClientSent to client.buildClientReceived;
        then message constructTimerBase from client.buildTimerSent to timer.buildTimerReceived;
        then message launchWorker from timer.launchSent to worker.launchReceived;
        then message ready of ReadySignal from guard.readySent to timer.readyReceived;
        then message openGate from timer.gateOpenSent to worker.gateOpenReceived;
        then message firstTick of TickRequest from worker.tickSent to client.tickReceived;
        then message tickReply of TickResult from client.resultSent to worker.resultReceived;
    }

    // -------------------------------------------------------------------------
    // Shutdown sequence: why the last tick cannot see a partly destroyed object
    // -------------------------------------------------------------------------
    occurrence def ShutdownSequence {
        doc
        /*
         * Destroying Managed<Leaf>. C++ destroys the most-derived part first,
         * so the guard sends stop before the leaf is touched; the timer then
         * joins the worker in its own destructor.
         */
        ref part owningFunction : PeriodicTimerUseCases::OwningFunction {
            event occurrence destroySent;
        }
        ref part guard : LifecycleGuard {
            event occurrence destroyReceived;
            then event occurrence stopSent;
            then event occurrence destroyClientSent;
        }
        ref part timer : PeriodicTimer {
            event occurrence stopReceived;
            then event occurrence wakeSent;
            then event occurrence destroyTimerReceived;
            then event occurrence joinSent;
        }
        ref part worker : WorkerThread {
            event occurrence wakeReceived;
            then event occurrence joinReceived;
        }
        ref part client : PeriodicClient {
            event occurrence destroyClientReceived;
            then event occurrence destroyTimerSent;
        }

        message destroyTask from owningFunction.destroySent to guard.destroyReceived;
        then message requestStop of StopRequest from guard.stopSent to timer.stopReceived;
        then message wakeWorker from timer.wakeSent to worker.wakeReceived;
        then message destroyClient from guard.destroyClientSent to client.destroyClientReceived;
        then message destroyTimer from client.destroyTimerSent to timer.destroyTimerReceived;
        then message joinWorker from timer.joinSent to worker.joinReceived;
    }

    // -------------------------------------------------------------------------
    // Views
    // -------------------------------------------------------------------------
    view lifecycleStates : StandardViewDefinitions::StateTransitionView {
        doc /* Timer lifecycle state machine. */
        expose PeriodicTimerBehavior::TimerLifecycle::**;
    }

    view workerLoopFlow : StandardViewDefinitions::ActionFlowView {
        doc /* The worker thread's loop. */
        expose PeriodicTimerBehavior::WorkerLoop::**;
    }

    view startupOrder : StandardViewDefinitions::SequenceView {
        doc /* Construction and start-gate handshake. */
        expose PeriodicTimerBehavior::StartupSequence::**;
    }

    view shutdownOrder : StandardViewDefinitions::SequenceView {
        doc /* Stop, destruction and join order. */
        expose PeriodicTimerBehavior::ShutdownSequence::**;
    }
}
