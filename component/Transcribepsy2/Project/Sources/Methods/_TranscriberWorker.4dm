//%attributes = {"invisible":true,"preemptive":"incapable"}
// Runs in worker "TranscribePsy2.<epoch>": hosts exactly one _TranscriberAgent,
// whose SystemWorker callbacks are serviced by this worker's event loop.
// Every message is bound to a session epoch; a message for another epoch, or
// for a session that is already retired, never touches a running session.
#DECLARE($operation : Text; $state : Object; $data : Variant; $events : Object)
var TranscribePsy2_Agent : cs._TranscriberAgent
Case of
	: ($operation="start")
		If (TranscribePsy2_Agent=Null)
			TranscribePsy2_Agent:=cs._TranscriberAgent.new($state; $data; $events)
			TranscribePsy2_Agent.launch()
		End if
	: (TranscribePsy2_Agent=Null)
		KILL WORKER  // stale message: this name was started only to receive it
	: ($state=Null)
	: (String($state.epoch)#TranscribePsy2_Agent.state.epoch)
	: ($operation="retire")
		TranscribePsy2_Agent:=Null
		KILL WORKER
	Else  // stop | kill | deadline | flush | pause | resume | get_stats | feed
		TranscribePsy2_Agent.control($operation; $data)
End case
