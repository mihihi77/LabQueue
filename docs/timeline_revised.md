# **1\. Revised project timeline**

| Phase | Duration | Objective | Deadline |
| ---| ---| ---| --- |
| Phase 1 — Planning | 16 Dec | Architecture, environment, code contracts | 16 Dec |
| Phase 2 — Core development | 17–18 Dec | Independent module implementation | 18 Dec |
| Phase 3 — Integration | 19–20 Dec | Functional end-to-end MVP | 20 Dec |
| Phase 4 — Fault tolerance and testing | 21–22 Dec | Complete and validate the system | 22 Dec, 12:00 |
| Phase 5 — Final deliverables | 19–24 Dec | Report, slides, video and source code | 24 Dec, 20:00 |

December 2026 — documentation begins during integration, not after development.
# **2\. Detailed daily schedule**
## **19 December — Integration and report preparation**
*   Complete any outstanding Phase 2 tasks.
*   Merge compatible modules into `develop`.
*   Connect the coordinator to Oracle Database.
*   Integrate the worker and CLI.
*   Establish the full job submission and execution workflow.
*   Create the report structure and assign writing responsibilities.

**Target:** One client can submit a job, one worker can execute it, and the result is stored in Oracle.
## **20 December — Complete the basic MVP**
*   Enable multiple concurrent workers.
*   Integrate periodic heartbeats.
*   Complete job status and worker listing commands.
*   Resolve integration bugs.
*   Begin writing technical report sections.
*   Create the initial presentation slides.
*   Draft the demo video script.

**Target:** A working distributed job queue without requiring crash recovery to be fully implemented yet.
## **21 December — Fault tolerance**
*   Implement worker failure detection.
*   Implement automatic job reassignment.
*   Enforce retry limits.
*   Implement execution timeouts.
*   Reject stale results.
*   Verify coordinator restart recovery.
*   Conduct preliminary fault-injection tests.

**Target:** All mandatory features are implemented.
## **22 December — Testing and demo recording**
**12:00: Feature freeze.**
*   Complete functional and integration tests.
*   Conduct performance benchmarks.
*   Record actual test results.
*   Record the demo video using the stable application.
*   Add test results and performance evaluation to the report and slides.
*   Fix critical bugs only.

**Target:** A tested system, recorded demo footage and nearly completed documentation.
## **23 December — Finalize all deliverables**
*   Complete and proofread the report.
*   Finalize the presentation slides.
*   Edit and export the demo video.
*   Update the README and installation instructions.
*   Clean up source code.
*   Verify that the report, slides and video accurately reflect the implementation.

**Target:** All four deliverables are ready for review.
## **24 December — Final verification and submission**
*   Perform a clean build and final system test.
*   Review the report as a group.
*   Verify slide consistency.
*   Watch the entire exported demo video.
*   Merge the stable code into `main`.
*   Prepare the submission package.
*   Submit before the internal deadline of 20:00.
*   Verify successful submission.
# **3\. Final deliverable ownership**

| Deliverable | Primary owner | Supporting members |
| ---| ---| --- |
| Source code and final release | [@Thu Minh](#user_mention#252245216) | All members |
| Report | [@Nguyen Hoang Gia An](#user_mention#119439505) | All members write their technical sections |
| Demo video | [@LINH TRAN GIA](#user_mention#119463954) | Members 1, 4 and 5 |
| Fault-tolerance testing and evidence | [@Tram Ha Ngoc Bao](#user_mention#318626696) | Members 2 and 3 |
| Presentation slides | [@Han Nguyen Xuan Minh](#user_mention#119463965) | All members |

The primary owner is responsible for assembling and reviewing the deliverable, not producing all its content alone.
# **4\. Revised individual responsibilities**

| Member | 19–20 Dec | 21–22 Dec | 23–24 Dec |
| ---| ---| ---| --- |
| M1 — Coordinator | Integrate all modules, resolve protocol and build problems | Integrate recovery, fix concurrency issues | Final code review, clean build, release and submission |
| M2 — Database | Integrate Oracle and scheduler; assemble report outline | Transactional recovery and database testing | Assemble and proofread report |
| M3 — Worker | Integrate worker, execution engine and heartbeats | Timeouts, process cleanup and demo recording | Edit and export demo video |
| M4 — Recovery | Integrate monitor and heartbeat tracking | Failure recovery, fault injection and evidence collection | Review reliability claims and technical correctness |
| M5 — Client | Integrate CLI, begin slides and test scripts | Integration tests and performance benchmarks | Finalize slides, charts and user instructions |

# **5\. Report structure and writing allocation**
Everyone should begin writing their assigned section now.

| Section | Responsible member |
| ---| --- |
| Abstract | M1 |
| Introduction and problem statement | M1 |
| Project objectives and requirements | M1 |
| System architecture | M1 |
| Communication protocol | M1 |
| Database design and ERD | M2 |
| Job scheduling and concurrency control | M2 |
| Worker execution and process management | M3 |
| Inter-process communication | M3 |
| Fault-tolerance mechanisms | M4 |
| Failure recovery algorithms | M4 |
| Client application | M5 |
| Testing methodology | M5 |
| Performance evaluation | M5 |
| Limitations and future improvements | M4 |
| Conclusion | M1 |
| Final formatting and compilation | M2 |

Each member should submit their theoretical and implementation sections by **21 December, 23:59**. Actual test results can be added on December 22.
# **6\. Demo video plan**
I'd aim for a **4–6-minute video**, unless your lecturer specifies a different duration.

| Segment | Content | Duration |
| ---| ---| --- |
| Introduction | Problem and system architecture | 30 sec |
| System initialization | Start coordinator and multiple workers | 30 sec |
| Normal execution | Submit jobs and display results | 60 sec |
| Concurrent execution | Show multiple workers processing jobs | 45 sec |
| Fault tolerance | Terminate an active worker and demonstrate reassignment | 90 sec |
| Conclusion | Retry behavior, results and limitations | 30 sec |

The failure recovery scenario should be the centerpiece of the video because it demonstrates the distinguishing feature of your project.