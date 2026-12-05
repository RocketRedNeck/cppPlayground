// =============================================================================
// Controller Unit: the larger system that hosts the Periodic Timer feature.
//
// Only the parts the Periodic Timer feature touches are modeled in any detail.
// The other controller functions (health monitor, sensor sampling) are stubs
// that show where future clients of the feature would plug in.
//
// Feature model: periodic-timer/*.sysml
// =============================================================================
package ControllerSystem {
    doc
    /*
     * System context for the Controller Unit. A Controller Unit runs several
     * independent periodic activities (status indication, health monitoring,
     * sensor sampling). The Periodic Timer feature gives all of them one
     * reusable, lifetime-safe way to run work at a fixed interval.
     */

    private import ScalarValues::*;
    private import ISQ::DurationValue;
    private import PeriodicTimerFeature::*;
    private import PeriodicTimerLogical::*;

    // -------------------------------------------------------------------------
    // External actors
    // -------------------------------------------------------------------------
    part def Operator {
        doc /* Person who watches the controller's status indicator. */
    }
    part def MaintenanceTool {
        doc /* Laptop or service tool that reads the diagnostic console. */
    }

    // -------------------------------------------------------------------------
    // System requirements (parents of the feature requirements)
    // -------------------------------------------------------------------------
    requirement def ControllerRequirement {
        doc /* Base for Controller Unit requirements; the subject is the whole unit. */
        subject unit : ControllerUnit;
    }

    requirement <'SYS-1'> aliveIndication : ControllerRequirement {
        doc
        /*
         * The controller shall show that it is running by blinking its status
         * indicator: 500 ms on, 500 ms off.
         */
        attribute blinkHalfPeriod : DurationValue = 0.5 [SI::s];
    }

    requirement <'SYS-2'> orderlyShutdown : ControllerRequirement {
        doc
        /*
         * On a shutdown command the controller shall stop all periodic activity
         * within 100 ms, without faults or hangs.
         */
        attribute maxShutdownTime : DurationValue = 0.1 [SI::s];
        attribute shutdownTime : DurationValue;
        require constraint { shutdownTime <= maxShutdownTime }
    }

    requirement <'SYS-3'> readableDiagnostics : ControllerRequirement {
        doc
        /*
         * Diagnostic output shall be readable by a maintenance tool: one message
         * per line, never mixed between sources.
         */
    }

    requirement <'SYS-4'> buildTimeIntegrationChecks : ControllerRequirement {
        doc
        /*
         * Mistakes made while integrating a new controller function shall be
         * caught when the software is built wherever possible, not in the field.
         */
    }

    // -------------------------------------------------------------------------
    // Structure
    // -------------------------------------------------------------------------
    port def StatusLedPort {
        doc /* Drive signal to the physical status LED. */
        out attribute ledOn : Boolean;
    }

    part def StatusIndicationFunction {
        doc
        /*
         * Blinks the status indicator. First client of the Periodic Timer
         * feature (the "Blinky" task in ThreadedBlinkyDemo/main.cpp).
         */
        port led : StatusLedPort;
        part blinkTask : ManagedPeriodicTask {
            part :>> timer {
                attribute :>> interval = 0.5 [SI::s];
            }
            part :>> client : StatusBlinker;
        }
    }

    part def HealthMonitorFunction {
        doc /* Future client of the Periodic Timer feature (heartbeat). Not modeled further. */
    }

    part def SensorSamplingFunction {
        doc /* Future client of the Periodic Timer feature (sampling loop). Not modeled further. */
    }

    part def ControllerUnit {
        doc /* The system of interest. */
        port statusLed : StatusLedPort;
        port console : TextOutPort;

        part statusIndication : StatusIndicationFunction;
        part healthMonitor : HealthMonitorFunction;
        part sensorSampling : SensorSamplingFunction;
        part diagnostics : OutputSerializer;

        connect statusIndication.led to statusLed;
        connect statusIndication.blinkTask.client.text to diagnostics.lines;
    }

    // The configured system
    part controller : ControllerUnit;

    satisfy aliveIndication by controller.statusIndication;
    satisfy orderlyShutdown by controller;
    satisfy readableDiagnostics by controller.diagnostics;
    satisfy PeriodicTimerRequirements::serializedOutput by controller.diagnostics;
    satisfy buildTimeIntegrationChecks by controller.statusIndication.blinkTask.guard;

    // -------------------------------------------------------------------------
    // System use cases (realized in part by the Periodic Timer feature)
    // -------------------------------------------------------------------------
    use case def MonitorControllerStatus {
        doc /* The operator glances at the status indicator to confirm the controller is alive. */
        subject unit : ControllerUnit;
        actor viewer : Operator;
        objective {
            doc /* The operator can tell at a glance whether the controller is running. */
        }
        include use case runBlink : PeriodicTimerUseCases::RunPeriodicTask;
    }

    use case def ShutDownController {
        doc /* The controller is commanded to shut down and stops every periodic activity cleanly. */
        subject unit : ControllerUnit;
        actor viewer : Operator;
        objective {
            doc /* No periodic task is still running, or half-destroyed, once shutdown completes. */
        }
        include use case stopTasks : PeriodicTimerUseCases::StopPeriodicTask;
    }

    use case def ReadDiagnostics {
        doc /* A maintenance tool reads the controller's diagnostic console. */
        subject unit : ControllerUnit;
        actor tool : MaintenanceTool;
    }

    // -------------------------------------------------------------------------
    // Views
    // -------------------------------------------------------------------------
    view systemRequirements : StandardViewDefinitions::GeneralView {
        doc /* Controller Unit requirements. */
        expose ControllerSystem::ControllerRequirement;
        expose ControllerSystem::aliveIndication;
        expose ControllerSystem::orderlyShutdown;
        expose ControllerSystem::readableDiagnostics;
        expose ControllerSystem::buildTimeIntegrationChecks;
    }

    view systemStructure : StandardViewDefinitions::InterconnectionView {
        doc /* Controller Unit functions and where the Periodic Timer feature is used. */
        expose ControllerSystem::ControllerUnit::**;
    }
}
