# Cost of the editor log device

[Documentation](../README.md)

TurboMCP keeps the last 2048 log lines of the editor for `ReadTurboMCPEditorLog`. The log device is always
active, so each log line pays for it. This document records the cost (issue #65, X-149).

## Result

- The current device adds 0.35 to 0.86 microseconds to one `UE_LOG` line from one thread.
- 1000 lines in one frame from one thread therefore cost less than 1 ms.
- With 8 threads that log without a pause, the current device adds 1.3 to 1.4 microseconds per line and thread.
  The 1.0.0 device adds 2.2 to 2.4 microseconds.
- A read of the full ring takes 0.21 ms or less while 4 threads write. The 1.0.0 device needs up to 0.55 ms.
- No more code change is necessary. The shared lock dominates only when several threads write without a
  pause, at about 2 million lines per second.

## The two devices

| Part | 1.0.0 | Current (commit `584a6f10`) |
| --- | --- | --- |
| Category | A new string for each line | An `FName`, no conversion |
| Record in the ring | By value | A shared pointer |
| Memory of the old record | Released inside the lock | Released after the lock |
| Read | Copies the text of 2048 records inside the lock | Copies 2048 pointers inside the lock |

## Method

- Test `TurboMCP.Performance.EditorLogDevice`, suite `test-editor-log-cost`. No profile runs the suite by default.
- Unreal 5.9.0, Development Editor, Windows 11, AMD Ryzen 9 7900 (24 logical cores).
- One process holds both devices. The test contains a copy of the 1.0.0 device.
- A line has 120 characters. Each number is the median of 7 repeats, in ns per line and thread.
- "Device alone" calls `Serialize` directly, 20000 lines per thread. An empty device costs 2 to 4 ns.
- "`UE_LOG`" goes through `GLog` with the other devices of the editor, 1000 lines per thread. The device of
  the plugin stops during this part.
- "Read" is 100 reads of a full ring while 4 threads write without a pause.
- Run A is `4a7ba01ba816426c993c54b651519029`. Runs B, C and D are the three repeats in
  `70801f3f22694260bb802f9d4dab05bd`.

## Numbers

| Measurement | Device | Run A | Run B | Run C | Run D |
| --- | --- | --- | --- | --- | --- |
| Device alone, 1 thread | 1.0.0 | 176 | 175 | 177 | 135 |
| | Current | 109 | 152 | 106 | 157 |
| Device alone, 4 threads | 1.0.0 | 659 | 610 | 629 | 592 |
| | Current | 480 | 447 | 506 | 451 |
| Device alone, 8 threads | 1.0.0 | 1882 | 1641 | 2428 | 1668 |
| | Current | 2695 | 1303 | 1410 | 1381 |
| `UE_LOG`, 1 thread | None | 1745 | 1586 | 1577 | 1463 |
| | 1.0.0 | 2184 | 2109 | 2140 | 2260 |
| | Current | 2177 | 1931 | 2014 | 2323 |
| `UE_LOG`, 4 threads | None | 1904 | 1984 | 1761 | 1754 |
| | 1.0.0 | 3366 | 2428 | 2386 | 3272 |
| | Current | 2386 | 2596 | 2411 | 2488 |
| `UE_LOG`, 8 threads | None | not run | 2165 | 2084 | 2164 |
| | 1.0.0 | not run | 4539 | 4279 | 4519 |
| | Current | not run | 3523 | 3466 | 3414 |

| Read, 4 writers | Run A | Run B | Run C | Run D |
| --- | --- | --- | --- | --- |
| 1.0.0, median (maximum), ms | 0.312 (0.495) | 0.283 (0.552) | 0.237 (0.381) | 0.292 (0.509) |
| Current, median (maximum), ms | 0.082 (0.197) | 0.142 (0.205) | 0.135 (0.177) | 0.168 (0.195) |

## Limits

- The numbers are valid for one machine. Other processes ran on the machine during the measurement.
- The value 2695 of run A did not occur again. Runs B, C and D do not explain it.
- With 1 thread, and in some runs with 4 threads, the difference between the devices is inside the spread.
- `UE_LOG` shows a larger added cost than the device alone. The test does not show the cause.
- The 1.0.0 read does not build the text of the answer, so its time is a lower bound.
- The test restarts the device of the plugin. The retained log history of the session is lost.
