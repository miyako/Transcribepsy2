//%attributes = {"invisible":true}
// Waits up to $seconds until every host callback of a session has run.
#DECLARE($state : Object; $seconds : Real)->$drained : Boolean
var $deadline : Real
$deadline:=Milliseconds+($seconds*1000)
While (($state.pendingCallbacks>0) & (Milliseconds<$deadline))
	DELAY PROCESS(Current process; 3)
End while
$drained:=$state.pendingCallbacks=0
DELAY PROCESS(Current process; 10)  // let the relay finish recording the last event
