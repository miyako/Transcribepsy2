//%attributes = {"invisible":true,"preemptive":"incapable"}
// Runs in worker "TranscribePsy2.callbacks.<epoch>": calls host formulas in
// arrival order with a copied frame, so a slow or failing host callback never
// blocks protocol parsing in the session worker.
//
// An error raised by host code is handled by the host's own error handling
// (4D does not route it to this component's handler), and it aborts this
// method. The callback is therefore marked as running before the call and
// cleared after it: a mark still set at the next message means the previous
// callback aborted, and it is counted in state.callbackErrors.
#DECLARE($formula : 4D.Function; $frame : Object; $state : Object)
var $previous : Text
var $errors : Collection
var CLI_LastErrors : Collection
If ($state#Null)
	Use ($state)
		If (Bool($state.callbackRunning))
			$state.callbackErrors:=$state.callbackErrors+1
			$state.lastCallbackError:=New shared object("code"; "callback_aborted"; "message"; "a host callback ended with an unhandled error"; "event"; String($state.callbackEvent))
		End if
		$state.callbackRunning:=False
		If ($formula#Null)
			$state.pendingCallbacks:=$state.pendingCallbacks-1
			$state.callbackRunning:=True
			$state.callbackEvent:=String($frame.kind)
		End if
	End use
End if
If ($formula=Null)
	KILL WORKER  // queued by _TranscriberAgent.finish() after every pending frame
	return
End if
$previous:=Method called on error(ek local)
CLI_LastErrors:=Null
ON ERR CALL("_CaptureError"; ek local)
$formula.call(Null; $frame)
ON ERR CALL($previous; ek local)
$errors:=CLI_LastErrors
CLI_LastErrors:=Null
If ($state#Null)
	Use ($state)
		$state.callbackRunning:=False
		If ($errors#Null)
			$state.callbackErrors:=$state.callbackErrors+1
			$state.lastCallbackError:=New shared object("code"; "callback_error"; "message"; "a host callback raised an error"; "event"; String($frame.kind))
			$state.lastCallbackError.errors:=$errors.copy(ck shared; $state)
		End if
	End use
End if
