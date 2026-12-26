# Code review, 2026-12-26

Review of the whole repository (without `third_party/`) at commit `7ffe37e`, before the 2.0.0 release.
It found 25 problems. 13 were fixed for 2.0.0, see the *Fixed* section in [CHANGELOG.md](../CHANGELOG.md).
**The 12 below are still open**, planned for 2.0.1.

They were found by reading the code; most have not been reproduced in the running app yet. Start each fix with a
failing test. Line numbers are those of the 2.0.0 release and will drift, so the function is named too.

## Importing files

### 1. Only the last hour of a longer log is kept
- **Where:** `src/mainwindow.cpp:2251`, `processChart()`
- **Problem:** "Keep data for" (3600 s by default, which is also the maximum) trims imported data like live data. The message still reports all values as imported.
- **Example:** an 8-hour CSV log shows only its final hour in the chart and the Samples table.
- **Idea:** skip the `removeBefore()` trimming for data from a file or from the parser memory. Graphs kept off the chart by the options (`hiddenGraphs`) are trimmed in the same function.

### 2. The chart can look empty after an import
- **Where:** `src/mainwindow.cpp:1577`, `updateChartRanges()`
- **Problem:** with auto-scroll on, the X axis follows the last time stamp of the live parser. Imported data is parsed by another `Parser`, so its times are ignored.
- **Example:** run the demo at 15:00, stop it, import a log recorded at 10:00: the view stays at 15:00.
- **Idea:** follow the newest key in the chart's graphs, or turn auto-scroll off on import.

### 3. Raw logs with unlabelled values create a channel per time stamp
- **Where:** `src/core/parser.cpp:185`, `Parser::parse()`
- **Problem:** the token before a number becomes its label, including the time stamp that starts the line. Also affects live data that starts with a time of day.
- **Example:** `2024-01-01T10:00:00.000Z 1.23 4.56` creates a graph named `2024-01-01T10:00:00.000Z`.
- **Idea:** remove the recognised time stamp token before looking for labels.

### 4. Raw Teleplot logs can't be loaded back
- **Where:** `src/core/parser.cpp:145`, `Parser::parse()`
- **Problem:** a line counts as Teleplot only if it starts with `>`, but the logger puts a time stamp in front.
- **Example:** `2024-01-01T10:00:00.000Z >temp:21.5` yields no values.
- **Idea:** also recognise `>` after a leading time stamp.

### 5. CSV import plots nothing with an External clock and no matching column
- **Where:** `src/core/parser.cpp:308`, `Parser::parseCSV()`
- **Problem:** with the time reference set to External and a label that is empty or not in the file, neither a clock column nor the time stamp search is used. Every sample gets time 0 and is dropped by the chart.
- **Example:** importing the app's own CSV log with an empty clock label reports "Imported N values", but the graphs are empty.
- **Idea:** use the `findTimeStamp()` branch whenever `clockColumn` is below 0.

## Time

### 6. Recording past midnight breaks the chart
- **Where:** `src/core/parser.cpp:46`, `Parser::appendSample()`; seen in `processChart()`
- **Problem:** sample times are milliseconds since midnight, so they jump back to 0. Old points are no longer trimmed, the Samples table is rebuilt on every batch and the Rate column goes blank.
- **Example:** record from 23:50 to 00:10: a line is drawn from the newest point back to 23:50.
- **Idea:** use a continuous time base, for example add a day when the time of day goes backwards. Loading logs that cross midnight has the same problem.

### 7. Reconnecting mixes old and new data when the time reference is "None"
- **Where:** `src/mainwindow.cpp:2692` (serial), `:2732` (demo), `:2925` (UDP)
- **Problem:** `parser.restartChartTimer()` starts at 0 again while the old graphs stay. Opening UDP also resets the clock of a running serial stream.
- **Example:** record 60 s, unplug and reconnect: new points land between the old ones.
- **Idea:** restart the clock only when the chart is empty or cleared.

### 8. Large external clock values overflow
- **Where:** `src/core/parser.cpp:161` and `:306`
- **Problem:** `qRound(double)` returns an `int`, so values above 2147483647 ms overflow.
- **Example:** epoch milliseconds (`ts 1700000000123 v 5`), or `millis()` after 24.8 days, plot nothing.
- **Idea:** `qRound64()`, then reduce the value to a range the chart supports. Related to 6.

## Data and statistics

### 9. Parser data export can put values from different moments on one row
- **Where:** `src/core/parser.cpp:332`, `Parser::getCSVReadyData()`
- **Problem:** each label's values are packed into a column without looking at the time, and there is no time column.
- **Example:** `a 1 b 2`, `b 3`, `a 4 b 5` is exported as `1,2`, `4,3`, `,5`.
- **Idea:** one row per record, empty cells for missing values, and a time column.

### 10. Statistics are counted twice after Load or Import
- **Where:** `src/mainwindow.cpp:2426`, `loadFromRAM()`, and `:3241`, `handleFileLoaded()`
- **Problem:** stored or imported samples are added on top of the existing `channelStats`.
- **Example:** after 1000 samples, Load on the Parser memory tab makes Count show 2000.
- **Idea:** clear `channelStats` before replaying stored data or importing.
- **Note:** partly fixed in 2.0.0. Changing Show graphs, Labels or Max graphs no longer causes it.

### 11. Parser memory grows without limit
- **Where:** `src/core/parser.cpp:365`, `Parser::appendSetToMemory()`
- **Problem:** Autosave is on by default and nothing trims the storage; "Keep data for" applies only to the chart.
- **Example:** 3 values per line at 100 lines/s need roughly 2.4 GB per day (estimated from 280 MB per million lines).
- **Idea:** limit the storage by age or sample count.

## Network

### 12. UDP messages that fail to send are shown as sent
- **Where:** `src/core/networkudp.cpp:45`, `NetworkUDP::write()`
- **Problem:** the result of `writeDatagram()` is ignored. With the default settings (empty address, port 0) the first send always fails.
- **Example:** sending `hello` shows `>> hello`, but nothing leaves the PC. A host name instead of an IP address fails the same way.
- **Idea:** reject an invalid address or port 0, return the write result and show an error in the text view.

## Seen while fixing the others

- **Lost serial port with Qt 5.15.19:** this version (tested with `5.15.19+kde` from Manjaro) reports no error when a pseudo terminal disappears, and keeps reading it in a busy loop. Auto-reconnect may therefore not work in builds with it. Not checked with a real USB adapter. Qt 6 is not affected; `cancelledReconnectClosesLog` in `tests/tst_mainwindow.cpp` is skipped where Qt does not report the loss.
- **Auto-reconnect with two real boards of the same model** is covered only by unit tests of the matching rules.
