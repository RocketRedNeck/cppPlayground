// =============================================================================
// Periodic Timer feature: deployment.
//
// Each periodic task gets one OS thread; the output serializer has no thread
// of its own and runs on whichever thread writes a line. Two configurations:
//
//   targetBoard   the Controller Unit itself (status-indicator blink task)
//   demoHost      the developer PC running ThreadedBlinkyDemo/main.exe, which
//                 runs one task of each design alternative side by side
// =============================================================================
package PeriodicTimerDeployment {
    doc /* Where the Periodic Timer feature runs. */

    private import ScalarValues::*;
    private import ISQ::DurationValue;
    private import PeriodicTimerFeature::*;
    private import PeriodicTimerLogical::*;

    // -------------------------------------------------------------------------
    // Execution platform
    // -------------------------------------------------------------------------
    part def ComputeNode {
        doc /* A processor board or PC. */
        attribute cpuCores : Natural;
        part os : OperatingSystem;
    }

    part def OperatingSystem {
        doc /* Provides processes, threads and a console stream. */
        attribute osName : String;
    }

    part def ApplicationProcess {
        doc /* One running program. */
        part image : SoftwareImage;
        part mainThread : ExecutionThread;
        part workerThreads : ExecutionThread[0..*];
        part consoleStream : ConsoleStream;
    }

    part def ExecutionThread {
        doc /* An OS thread (std::thread). */
    }

    part def ConsoleStream {
        doc /* Standard output (std::cout). */
    }

    part def SoftwareImage {
        doc /* The built executable. */
        attribute fileName : String;
        attribute toolchain : String;
        attribute languageStandard : String;
    }

    allocation def ThreadAllocation {
        doc /* Runs a logical worker thread on an OS thread. */
        end logicalThread : WorkerThread;
        end osThread : ExecutionThread;
    }

    // -------------------------------------------------------------------------
    // Configuration 1: Controller Unit target board
    // -------------------------------------------------------------------------
    part targetBoard : ComputeNode {
        attribute :>> cpuCores = 2;
        part :>> os {
            attribute :>> osName = "Embedded RTOS or Linux";
            part controllerApp : ApplicationProcess {
                part statusBlinkThread :> workerThreads;
            }
        }
    }

    allocation statusBlinkOnTarget : ThreadAllocation
        allocate ControllerSystem::controller.statusIndication.blinkTask.timer.worker
              to targetBoard.os.controllerApp.statusBlinkThread;
    allocate ControllerSystem::controller.diagnostics to targetBoard.os.controllerApp.consoleStream;

    // -------------------------------------------------------------------------
    // Configuration 2: developer PC running the demo (main.exe)
    // -------------------------------------------------------------------------
    part def BlinkyDemoApplication {
        doc
        /*
         * main() in ThreadedBlinkyDemo/main.cpp: one task of each design
         * alternative, both writing through the same output serializer.
         */
        part virtualBlink : ManagedPeriodicTask {
            part :>> timer = TimerDesign::virtualDispatch;
            part :>> client : StatusBlinker;
        }
        part crtpBlink : ManagedPeriodicTask {
            part :>> timer = TimerDesign::staticDispatch;
            part :>> client : StatusBlinker;
        }
        part console : OutputSerializer;

        connect virtualBlink.client.text to console.lines;
        connect crtpBlink.client.text to console.lines;
        @CodeRef { file = "main.cpp"; symbol = "main()"; }
    }

    part blinkyDemo : BlinkyDemoApplication;

    part demoHost : ComputeNode {
        part :>> os {
            attribute :>> osName = "Windows 11 x64";
            part demoProcess : ApplicationProcess {
                part :>> image {
                    attribute :>> fileName = "main.exe";
                    attribute :>> toolchain = "clang++ (Visual Studio 2022 LLVM)";
                    attribute :>> languageStandard = "C++17";
                }
                part virtualBlinkThread :> workerThreads;
                part crtpBlinkThread :> workerThreads;
            }
        }
    }

    allocation virtualBlinkOnHost : ThreadAllocation
        allocate blinkyDemo.virtualBlink.timer.worker to demoHost.os.demoProcess.virtualBlinkThread;
    allocation crtpBlinkOnHost : ThreadAllocation
        allocate blinkyDemo.crtpBlink.timer.worker to demoHost.os.demoProcess.crtpBlinkThread;
    allocate blinkyDemo.console to demoHost.os.demoProcess.consoleStream;

    // -------------------------------------------------------------------------
    // Views
    // -------------------------------------------------------------------------
    view targetDeployment : StandardViewDefinitions::GeneralView {
        doc /* Controller Unit board, its process and threads. */
        expose PeriodicTimerDeployment::targetBoard::**;
    }

    view demoDeployment : StandardViewDefinitions::GeneralView {
        doc /* Developer PC running main.exe, and the demo application it runs. */
        expose PeriodicTimerDeployment::demoHost::**;
        expose PeriodicTimerDeployment::blinkyDemo::**;
    }
}
