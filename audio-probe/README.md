# Audio Probe

A separate UWP test app for Xbox Dev Mode. This diagnostic branch builds only the player in the Build workflow. Keep it separate from the engine.

Install as an App with the x64 Microsoft.VCLibs.140.00 dependency. Start the player, check that its 32-second loop advances, and launch Ring Racers as a Game. Use the Guide to pause and resume the track. Read LocalState/probe.log via Device Portal. Each line starts with Unix milliseconds. Check the playback position across transitions, accounting for looping. A gap in timer events alone cannot establish that playback stopped. Quit the player after testing to stop the log.

To test the soundtrack fade automatically, put pause.txt in LocalState.
The probe consumes this file on launch and pauses its own loop for two
or three ticks at ticks 9, 30, and 60. The counter restarts on entry
to the background. Verify actual playback state in the log.
