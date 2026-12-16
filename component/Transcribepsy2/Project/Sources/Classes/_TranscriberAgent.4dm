// Owns one transcribepsy2-cli `serve` process. Lives in worker
// "TranscribePsy2.<epoch>" and is passed to 4D.SystemWorker.new() as its options
// object, so 4D calls onData / onDataError / onError / onTerminate on that
// worker as output arrives.
//
// stdout is NDJSON protocol v1: chunks are accumulated until LF and each line
// is validated (JSON object, protocol 1, Text kind, increasing seq, matching
// session) before dispatch. stderr is plain-text diagnostics, kept as a tail.

property worker : 4D.SystemWorker
property state; events : Object
property command; out; err; callbacks : Text
property dataType; encoding : Text
property hideWindow : Boolean
property currentDirectory : 4D.Folder
property stdinAudio; closing; killed; finalized; protocolFailed : Boolean
property stopTimeout; lastSeq : Real

Class constructor($state : Object; $payload : Object; $events : Object)
	This.state:=$state
	This.events:=$events
	If (This.events=Null)
		This.events:=New object
	End if
	This.command:=$payload.command
	This.stdinAudio:=Bool($payload.stdinAudio)
	This.stopTimeout:=Num($payload.stopTimeout)
	This.callbacks:="TranscribePsy2.callbacks."+$state.epoch
	This.out:=""
	This.err:=""
	This.lastSeq:=0
	This.closing:=False
	This.killed:=False
	This.finalized:=False
	This.protocolFailed:=False
	// SystemWorker options (read once by 4D.SystemWorker.new)
	This.dataType:="text"
	This.encoding:="UTF-8"
	This.hideWindow:=True
	This.currentDirectory:=Folder($payload.directory; fk platform path)

// -------------------------------------------------------------- lifecycle --

Function launch()
	var $previous : Text
	var $errors : Collection
	var CLI_LastErrors : Collection
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	This.worker:=4D.SystemWorker.new(This.command; This)
	ON ERR CALL($previous; ek local)
	$errors:=CLI_LastErrors
	CLI_LastErrors:=Null
	If (This.worker=Null)
		This._fail("launch_failed"; "4D could not create the system worker for transcribepsy2-cli"; $errors)
		This.finish(Null)
	End if

Function control($operation : Text; $data : Variant)
	If ((This.worker=Null) | This.finalized)
		return
	End if
	Case of
		: ($operation="kill")
			This.killed:=True
			This.closing:=True
			This.worker.terminate()
		: ($operation="deadline")
			// Graceful stop did not finish within stopTimeout.
			If (Not(This.killed))
				This._fail("stop_timeout"; "transcribepsy2-cli did not stop within "+String(This.stopTimeout)+" s and was terminated"; Null)
				This.killed:=True
				This.worker.terminate()
			End if
		: ($operation="stop")
			If (This.closing)
				return
			End if
			This.closing:=True
			If (Not(This.stdinAudio))
				This._send("{\"cmd\":\"stop\"}"+Char(10))
			End if
			This.worker.closeInput()  // EOF is a graceful stop in every source mode
			CALL WORKER("TranscribePsy2.timer."+This.state.epoch; "_TranscriberTimer"; This.state; This.stopTimeout)
		: ($operation="feed")
			If (This.stdinAudio & Not(This.closing))
				This._send($data)
			End if
		Else  // flush | pause | resume | get_stats
			If (Not(This.stdinAudio) & Not(This.closing))
				This._send("{\"cmd\":\""+$operation+"\"}"+Char(10))
			End if
	End case

Function _send($message : Variant)
	var $previous : Text
	var CLI_LastErrors : Collection
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	This.worker.postMessage($message)
	ON ERR CALL($previous; ek local)
	CLI_LastErrors:=Null  // the process may already be exiting; onTerminate reports the outcome

// ------------------------------------------------------ SystemWorker events --

Function onData($worker : 4D.SystemWorker; $event : Object)
	If (This.protocolFailed)
		return
	End if
	This.out:=This.out+String($event.data)
	This._drain()

Function onDataError($worker : 4D.SystemWorker; $event : Object)
	This.err:=This.err+String($event.data)
	If (Length(This.err)>16384)
		This.err:=Substring(This.err; Length(This.err)-16383)
	End if

Function onError($worker : 4D.SystemWorker; $event : Object)
	This._fail("process_error"; "transcribepsy2-cli system worker failed"; $worker.errors)

Function onTerminate($worker : 4D.SystemWorker; $event : Object)
	If (Not(This.protocolFailed) & (Length(This.out)>0))
		If (Not(This.killed))
			This._fail("invalid_protocol"; "transcribepsy2-cli exited with an unterminated stdout line"; Null)
		End if
	End if
	This.finish($worker.exitCode)

// ---------------------------------------------------------------- protocol --

Function _drain()
	var $position : Integer
	var $line : Text
	$position:=Position(Char(10); This.out; *)
	While (($position>0) & Not(This.protocolFailed))
		$line:=Substring(This.out; 1; $position-1)
		This.out:=Substring(This.out; $position+1)
		This._line($line)
		$position:=Position(Char(10); This.out; *)
	End while
	If (Length(This.out)>262144)
		This._protocolError("a stdout frame exceeded the 262144-byte limit")
	End if

Function _line($line : Text)
	var $frame : Variant
	var $previous : Text
	var CLI_LastErrors : Collection
	If (Length($line)>262144)
		This._protocolError("a stdout frame exceeded the 262144-byte limit")
		return
	End if
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	$frame:=JSON Parse($line)
	ON ERR CALL($previous; ek local)
	If (CLI_LastErrors#Null)
		CLI_LastErrors:=Null
		This._protocolError("stdout line is not JSON: "+Substring($line; 1; 200))
		return
	End if
	If (Value type($frame)#Is object)
		This._protocolError("stdout line is not a JSON object: "+Substring($line; 1; 200))
		return
	End if
	If ((Value type($frame.protocol)#Is real) & (Value type($frame.protocol)#Is longint))
		This._protocolError("frame has no numeric protocol")
		return
	End if
	If ($frame.protocol#1)
		This._protocolError("unsupported protocol "+String($frame.protocol))
		return
	End if
	If (Value type($frame.kind)#Is text)
		This._protocolError("frame has no Text kind")
		return
	End if
	If ((Value type($frame.seq)#Is real) & (Value type($frame.seq)#Is longint))
		This._protocolError("frame has no numeric seq")
		return
	End if
	If ($frame.seq<=This.lastSeq)
		This._protocolError("seq "+String($frame.seq)+" is not greater than "+String(This.lastSeq))
		return
	End if
	This.lastSeq:=$frame.seq
	If (Value type($frame.session)#Is text)
		This._protocolError("frame has no Text session")
		return
	End if
	If ($frame.session#This.state.session)
		This._protocolError("frame session "+$frame.session+" does not match "+This.state.session)
		return
	End if
	This._dispatch($frame)

Function _dispatch($frame : Object)
	Case of
		: ($frame.kind="status")
			Use (This.state)
				This.state.cliState:=String($frame.state)
				If ((This.state.status#"failed") & (This.state.ready#Null))
					Case of
						: ($frame.state="listening")
							This.state.status:="running"
						: ($frame.state="paused")
							This.state.status:="paused"
						: ($frame.state="stopping")
							This.state.status:="stopping"
					End case
				End if
			End use
			This._deliver("onStatus"; This._statusEvent($frame))
		: ($frame.kind="ready")
			Use (This.state)
				This.state.ready:=OB Copy($frame; ck shared; This.state)
				This.state.backend:=String($frame.backend)
				If (This.state.status#"failed")
					This.state.status:="running"
				End if
			End use
			This._deliver("onReady"; $frame)
		: ($frame.kind="speech")
			This._deliver("onSpeech"; $frame)
		: ($frame.kind="partial")
			Use (This.state)
				This.state.partial:=String($frame.text)
				This.state.partialId:=String($frame.id)
			End use
			This._deliver("onPartial"; $frame)
		: ($frame.kind="final")
			Use (This.state)
				This.state.utteranceCount:=This.state.utteranceCount+1
				If (String($frame.text)#"")
					If (This.state.transcript#"")
						This.state.transcript:=This.state.transcript+" "
					End if
					This.state.transcript:=This.state.transcript+$frame.text
				End if
				If (This.state.partialId=String($frame.id))
					This.state.partial:=""
					This.state.partialId:=""
				End if
			End use
			This._deliver("onFinal"; $frame)
		: ($frame.kind="stats")
			Use (This.state)
				This.state.stats:=OB Copy($frame; ck shared; This.state)
			End use
			This._deliver("onStats"; $frame)
		: ($frame.kind="warning")
			Use (This.state)
				This.state.warningCount:=This.state.warningCount+1
				This.state.lastWarning:=OB Copy($frame; ck shared; This.state)
			End use
			This._deliver("onWarning"; $frame)
		: ($frame.kind="error")
			Use (This.state)
				This.state.errorCount:=This.state.errorCount+1
				If (Bool($frame.fatal))
					This.state.status:="failed"
					This.state.error:=New shared object("code"; String($frame.code); "message"; String($frame.message))
				End if
			End use
			This._deliver("onError"; $frame)
		: ($frame.kind="stopped")
			Use (This.state)
				This.state.stopped:=OB Copy($frame; ck shared; This.state)
			End use
			This._deliver("onStopped"; $frame)
	End case

Function _statusEvent($frame : Object)->$event : Object
	$event:=OB Copy($frame)
	$event.status:=This.state.status

Function _deliver($name : Text; $frame : Object)
	If (This.events[$name]=Null)
		return
	End if
	// Partials and stats are replaceable; drop them rather than queueing without bound.
	If ((($name="onPartial") | ($name="onStats")) & (This.state.pendingCallbacks>=256))
		Use (This.state)
			This.state.droppedCallbacks:=This.state.droppedCallbacks+1
		End use
		return
	End if
	Use (This.state)
		This.state.pendingCallbacks:=This.state.pendingCallbacks+1
	End use
	CALL WORKER(This.callbacks; "_TranscriberRelay"; This.events[$name]; $frame; This.state)

Function _protocolError($message : Text)
	This.protocolFailed:=True
	This.out:=""
	This._fail("invalid_protocol"; $message; Null)
	This._deliver("onError"; New object("protocol"; 1; "kind"; "error"; "code"; "invalid_protocol"; "message"; $message; "fatal"; True))
	If (This.worker#Null)
		This.killed:=True
		This.worker.terminate()
	End if

Function _fail($code : Text; $message : Text; $details : Collection)
	Use (This.state)
		If (This.state.status#"failed")
			This.state.status:="failed"
			This.state.error:=New shared object("code"; $code; "message"; $message)
			If ($details#Null)
				This.state.error.details:=$details.copy(ck shared; This.state)
			End if
		End if
	End use

Function finish($exitCode : Variant)
	var $status : Text
	var $event : Object
	If (This.finalized)
		return
	End if
	This.finalized:=True
	Use (This.state)
		This.state.exitCode:=$exitCode
		This.state.stderr:=This.err
		Case of
			: (This.state.status="failed")
			: (This.killed)
				This.state.status:="terminated"
			: (Value type($exitCode)=Is undefined)
				This.state.status:="failed"
				This.state.error:=New shared object("code"; "process_terminated"; "message"; "transcribepsy2-cli did not exit normally")
			: ($exitCode=Null)
				This.state.status:="failed"
				This.state.error:=New shared object("code"; "process_terminated"; "message"; "transcribepsy2-cli did not exit normally")
			: ($exitCode=0)
				This.state.status:="stopped"
			Else
				This.state.status:="failed"
				This.state.error:=New shared object("code"; "process_exited"; "message"; "transcribepsy2-cli exited with code "+String($exitCode)+This._stderrSuffix())
		End case
		This.state.finished:=True
	End use
	$status:=This.state.status
	$event:=New object("protocol"; 1; "kind"; "status"; "state"; "finished"; "status"; $status; "exitCode"; $exitCode; "error"; Null)
	If (This.state.error#Null)
		$event.error:=OB Copy(This.state.error)
	End if
	This._deliver("onStatus"; $event)
	This.worker:=Null
	If (Storage.TranscribePsy2_sessions#Null)
		Use (Storage.TranscribePsy2_sessions)
			OB REMOVE(Storage.TranscribePsy2_sessions; This.state.epoch)
		End use
	End if
	// Retire the relay after every queued callback, then this worker.
	CALL WORKER(This.callbacks; "_TranscriberRelay"; Null; Null; This.state)
	CALL WORKER(Current process name; "_TranscriberWorker"; "retire"; This.state; Null; Null)

Function _stderrSuffix()->$suffix : Text
	If (This.err#"")
		$suffix:=": "+Substring(This.err; 1; 2000)
	End if
