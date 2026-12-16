//%attributes = {"invisible":true,"preemptive":"incapable"}
// Runs in worker "TranscribePsy2.timer.<epoch>": enforces the graceful stop
// timeout without blocking the session worker's event loop.
#DECLARE($state : Object; $seconds : Real)
DELAY PROCESS(Current process; $seconds*60)
If (Not(Bool($state.finished)))
	CALL WORKER("TranscribePsy2."+$state.epoch; "_TranscriberWorker"; "deadline"; $state; Null; Null)
End if
KILL WORKER
