//%attributes = {"invisible":true}
// Waits up to $seconds for $condition ("finished" | "ready") on a session state.
#DECLARE($state : Object; $condition : Text; $seconds : Real)->$reached : Boolean
var $deadline : Real
$deadline:=Milliseconds+($seconds*1000)
Repeat
	Case of
		: ($condition="ready")
			$reached:=($state.ready#Null) | Bool($state.finished)
		Else
			$reached:=Bool($state.finished)
	End case
	If (Not($reached))
		DELAY PROCESS(Current process; 3)
	End if
Until ($reached | (Milliseconds>$deadline))
