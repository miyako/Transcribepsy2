//%attributes = {"invisible":true}
var $ignored : Integer
var $parameter; $name; $target; $missing; $folderPath; $message; $literal : Text
var $request; $result; $report; $state; $events; $session; $frame; $model : Object
var $tool : cs.TranscribePsy2.Transcriber
var $requestFile; $statusFile : 4D.File
var $renamedExecutable : 4D.File
var $invalid; $options : Variant
var $initial : Text
var HOST_StatusFile : 4D.File
var HOST_Phase : Text
var HOST_PreviousHandler : Text
$ignored:=Get database parameter(User param value; $parameter)
If (Is Windows)
	$requestFile:=File($parameter; fk platform path)
Else
	$requestFile:=File($parameter; fk posix path)
End if
$request:=JSON Parse($requestFile.getText())
If (Is Windows)
	$statusFile:=File($request.status; fk platform path)
Else
	$statusFile:=File($request.status; fk posix path)
End if
$statusFile.setText("{\"success\":false,\"phase\":\"starting\"}")
HOST_StatusFile:=$statusFile
HOST_Phase:="constructor"
HOST_PreviousHandler:=Method called on error(ek local)
ON ERR CALL("Host_error"; ek local)
$target:="macOS-universal"
$missing:="/nonexistent dir/model.gguf"
If (Is Windows)
	$target:="Windows-x64"
	$missing:="C:\\nonexistent dir\\model.gguf"
End if
Use (Storage)
	Storage.smoke:=New shared collection
End use
$tool:=cs.TranscribePsy2.Transcriber.new($target)
$report:=New object("success"; True; "finished"; False; "cases"; New collection)
$report.compiled:=$tool._cli.compiled
HOST_Phase:="renamed executable"
If (Is Windows)
	$renamedExecutable:=File($request.executable; fk platform path)
Else
	$renamedExecutable:=File($request.executable; fk posix path)
End if
$report.renamedExecutable:=cs.TranscribePsy2._Process.new().execute($renamedExecutable; New collection("--version"))
If (Not($report.renamedExecutable.ok))
	$report.success:=False
End if

HOST_Phase:="feature cases"
If ($request.expectCompiled#$report.compiled)
	$report.success:=False
End if
$report.cases.push($tool.version())
$report.cases.push($tool.permission(False))
For each ($result; $report.cases)
	If (Not($result.ok))
		$report.success:=False
	End if
End for each
$result:=$tool.version()
$report.version:=$result
If (Not($result.ok))
	$report.success:=False
Else
	If ($result.value.version#"21.0.1")
		$report.success:=False
	End if
End if
$report.devices:=$tool.devices()

HOST_Phase:="CLI errors"
$report.invalid:=$tool._decode($tool._cli.execute(New collection("check"; "--model"; "m.gguf"; "--threads"; "four")); "check")
$report.notGguf:=$tool.check(New object("model"; $requestFile))
$report.missingModel:=$tool.check(New object("model"; $missing))
$report.optionErrors:=New collection
$report.optionErrors.push($tool.check(Null))
$report.optionErrors.push($tool.check(New object("model"; $requestFile; "threads"; 1.5)))
$report.optionErrors.push($tool.check(New object("model"; $requestFile; "bogus"; 1)))
$report.optionErrors.push($tool.check(New object("model"; $requestFile; "backend"; 1)))
$report.optionErrors.push($tool.transcribeFile($missing; New object("model"; $requestFile)))
$report.optionErrors.push($tool.transcribeFile(42; New object("model"; $requestFile)))

HOST_Phase:="session validation"
$report.startRejected:=New collection
For each ($options; New collection(Null; New object("model"; 1); New object("model"; $missing); \
	New object("model"; $requestFile; "threads"; "4"); New object("model"; $requestFile; "unknown"; True); \
	New object("model"; $requestFile; "stopTimeout"; 0); New object("model"; $requestFile; "prewarm"; "no")))
	$report.startRejected.push(OB Copy(cs.TranscribePsy2.Transcriber.new($target).start($options; Null)))
End for each
$report.startRejected.push(OB Copy(cs.TranscribePsy2.Transcriber.new($target).start(New object("model"; $requestFile); New object("onFinal"; "not a formula"))))
$report.startRejected.push(OB Copy(cs.TranscribePsy2.Transcriber.new($target).start(New object("model"; $requestFile); New object("onEverything"; Formula(Smoke_record("x"; $1))))))
$report.idle:=cs.TranscribePsy2.Transcriber.new($target).getStatus()

HOST_Phase:="session failure lifecycle"
$session:=cs.TranscribePsy2.Transcriber.new($target)
$events:=New object("onStatus"; Formula(Smoke_record("onStatus"; $1)); "onError"; Formula(Smoke_record("onError"; $1)); \
	"onReady"; Formula(Smoke_record("onReady"; $1)); "onFinal"; Formula(Smoke_record("onFinal"; $1)))
$state:=$session.start(New object("model"; $requestFile; "source"; "mic"); $events)
$initial:=$state.status
$report.duplicate:=OB Copy($session.start(New object("model"; $requestFile); Null))
$report.startedRunning:=$session.isRunning()
$report.failureFinished:=Smoke_wait($state; "finished"; 60)
$report.failureInitial:=$initial
$report.failure:=OB Copy($state)
$report.failureDrained:=Smoke_drain($state; 10)
$report.failureEvents:=Smoke_events()
$report.failureRunning:=$session.isRunning()
$session.flush()
$report.staleStop:=$session.stop()
$report.terminateFresh:=cs.TranscribePsy2.Transcriber.new($target).terminate(2)

HOST_Phase:="missing executable"
$result:=cs.TranscribePsy2._CLI.new("missing-cli"; $target).execute(New collection("--version"))
$report.missing:=$result
If ($result.error.code#"missing_executable")
	$report.success:=False
End if
$result:=cs.TranscribePsy2.Transcriber.new("unsupported-arm-target").version()
$report.unsupported:=$result
If ($result.error.code#"unsupported_architecture")
	$report.success:=False
End if
HOST_Phase:="launch failure"
$result:=cs.TranscribePsy2._Process.new().execute($requestFile; New collection)
$report.launch:=$result
If ($result.error.code#"launch_failed")
	$report.success:=False
End if
HOST_Phase:="malformed protocol"
$result:=$tool._decode(New object("ok"; True; "stdout"; "not json"; "stderr"; ""; "exitCode"; 0); "")
$report.protocol:=$result
If ($result.error.code#"invalid_protocol")
	$report.success:=False
End if
$report.protocolTypes:=New collection
For each ($name; New collection("{\"protocol\":true,\"version\":\"invalid\"}"; "{\"protocol\":false,\"version\":\"invalid\"}"))
	$result:=$tool._decode(New object("ok"; True; "stdout"; $name; "stderr"; ""; "exitCode"; 0); "")
	$report.protocolTypes.push($result)
	If ($result.ok | ($result.error.code#"invalid_protocol"))
		$report.success:=False
	End if
End for each
$result:=$tool._decode(New object("ok"; True; "stdout"; "{\"protocol\":null,\"version\":\"invalid\"}"; "stderr"; ""; "exitCode"; 0); "")
$report.protocolNull:=$result
If ($result.ok | ($result.error.code#"invalid_protocol"))
	$report.success:=False
End if
$report.protocolScalars:=New collection
For each ($name; New collection("true"; "false"; "null"; "1"; "[]"))
	$result:=$tool._decode(New object("ok"; True; "stdout"; $name; "stderr"; ""; "exitCode"; 0); "")
	$report.protocolScalars.push($result)
	If ($result.ok | ($result.error.code#"invalid_protocol"))
		$report.success:=False
	End if
End for each
$result:=$tool._decode(New object("ok"; True; "stdout"; "{\"protocol\":1,\"kind\":\"status\",\"seq\":1}\n"; "stderr"; ""; "exitCode"; 0); "check")
$report.protocolKind:=$result
$result:=$tool._decode(New object("ok"; True; "stdout"; "{\"protocol\":1,\"version\":\"0.1.0\"}\n{\"protocol\":1}\n"; "stderr"; ""; "exitCode"; 0); "")
$report.protocolLines:=$result
$result:=$tool._decode(New object("ok"; True; "stdout"; "{\"protocol\":1,\"kind\":\"warning\",\"seq\":1,\"code\":\"backend_fallback\",\"message\":\"m\"}\n{\"protocol\":1,\"kind\":\"check\",\"seq\":2}\n"; "stderr"; ""; "exitCode"; 0); "check")
$report.protocolWarning:=$result

HOST_Phase:="File argument"
$result:=cs.TranscribePsy2._CLI.new("transcribepsy2-cli"; $target).execute(New collection("check"; "--model"; $requestFile))
$frame:=JSON Parse(Split string($result.stdout; "\n")[0])
$message:=String($frame.message)
$literal:=Substring($message; Length("--model ")+1; Length($message)-Length("--model ")-Length(" is not a GGUF file"))
$report.fileArgument:=New object("exitCode"; $result.exitCode; "code"; $frame.code; "roundTrip"; JSON Parse($literal)=$parameter)
If (Not($report.fileArgument.roundTrip))
	$report.success:=False
End if
$report.rejectedArguments:=New collection
HOST_Phase:="scalar arguments"
For each ($invalid; New collection(123; 1.25; True; False; Null; Current date; Current time; New collection; New object))
	$result:=cs.TranscribePsy2._Process.new().execute($requestFile; New collection($invalid))
	$report.rejectedArguments.push(New object("type"; Value type($invalid); "result"; $result))
	If ($result.ok | ($result.error.code#"invalid_argument"))
		$report.success:=False
	End if
End for each
$report.rejectedNul:=New collection
HOST_Phase:="NUL arguments"
For each ($name; New collection(Char(0)+"prefix"; "middle"+Char(0)+"suffix"; "trailing"+Char(0)))
	$result:=cs.TranscribePsy2._Process.new().execute($requestFile; New collection($name))
	$report.rejectedNul.push($result)
	If ($result.ok | ($result.error.code#"invalid_argument"))
		$report.success:=False
	End if
End for each
$report.missingFile:=cs.TranscribePsy2._Process.new().execute(Null; New collection)
$report.missingArguments:=cs.TranscribePsy2._Process.new().execute($requestFile; Null)
If ($report.missingFile.ok | ($report.missingFile.error.code#"invalid_argument"))
	$report.success:=False
End if
If ($report.missingArguments.ok | ($report.missingArguments.error.code#"invalid_argument"))
	$report.success:=False
End if
HOST_Phase:="Folder argument"
$result:=cs.TranscribePsy2._CLI.new("transcribepsy2-cli"; $target).execute(New collection("check"; "--model"; $requestFile.parent))
$folderPath:=$requestFile.parent.path
If (Is Windows)
	$folderPath:=$requestFile.parent.platformPath
End if
$frame:=JSON Parse(Split string($result.stdout; "\n")[0])
$message:=String($frame.message)
$literal:=Substring($message; Length("--model ")+1; Length($message)-Length("--model ")-Length(" is not a regular file"))
$report.folderArgument:=New object("exitCode"; $result.exitCode; "code"; $frame.code; "roundTrip"; JSON Parse($literal)=$folderPath)
If (Not($report.folderArgument.roundTrip))
	$report.success:=False
End if

If ($request.model#Null)
	// Optional local evidence with a real model (HOST_TEST_REQUEST); not available in CI.
	HOST_Phase:="model sessions"
	$model:=New object("success"; True)
	$report.model:=$model
	$model.transcribe:=$tool.transcribeFile($request.audio; New object("model"; $request.model))
	If (Not($model.transcribe.ok))
		$model.success:=False
	Else
		If ($model.transcribe.value.text#$request.texts.join(" "))
			$model.success:=False
		End if
	End if
	// A: whole file as fast as inference allows; slow and failing callbacks.
	$session:=cs.TranscribePsy2.Transcriber.new($target)
	$events:=New object("onStatus"; Formula(Smoke_record("onStatus"; $1)); "onReady"; Formula(Smoke_record("onReady"; $1)); \
		"onSpeech"; Formula(Smoke_throw($1)); "onPartial"; Formula(Smoke_slow($1)); "onFinal"; Formula(Smoke_slow($1)); \
		"onStopped"; Formula(Smoke_record("onStopped"; $1)))
	$state:=$session.start(New object("model"; $request.model; "source"; "file"; "file"; $request.audio; "filePace"; "fast"; "statsIntervalMs"; 0); $events)
	$model.fileInitial:=$state.status
	$model.fileFinished:=Smoke_wait($state; "finished"; 60)
	$model.fileDrained:=Smoke_drain($state; 30)
	$model.fileState:=OB Copy($state)
	$model.fileEvents:=Smoke_events()
	$model.transcript:=$session.getTranscript()
	$session.clearTranscript()
	$model.cleared:=$session.getTranscript()
	If ((Not($model.fileFinished)) | ($state.status#"stopped") | ($state.utteranceCount#$request.texts.length) | ($model.transcript#$request.texts.join(" ")) | ($state.callbackErrors=0) | ($model.cleared#""))
		$model.success:=False
	End if
	// B: real-time pacing with pause / resume / flush / stats / graceful stop.
	$session:=cs.TranscribePsy2.Transcriber.new($target)
	$events:=New object("onStatus"; Formula(Smoke_record("onStatus"; $1)); "onFinal"; Formula(Smoke_record("onFinal"; $1)); \
		"onStats"; Formula(Smoke_record("onStats"; $1)); "onStopped"; Formula(Smoke_record("onStopped"; $1)))
	$state:=$session.start(New object("model"; $request.model; "source"; "file"; "file"; $request.audio; "partialIntervalMs"; 300; "statsIntervalMs"; 0; "stopTimeout"; 30); $events)
	$model.controlReady:=Smoke_wait($state; "ready"; 60)
	$model.controlStatusAfterReady:=$state.status
	DELAY PROCESS(Current process; 90)
	$session.pause()
	DELAY PROCESS(Current process; 30)
	$model.pausedStatus:=$state.status
	$session.resume()
	$session.flush()
	$session.getStats()
	DELAY PROCESS(Current process; 30)
	$model.stats:=$session.getStats()
	$model.stopped:=$session.stop(30)
	$model.controlDrained:=Smoke_drain($state; 30)
	$model.controlEvents:=Smoke_events()
	If ((Not($model.controlReady)) | ($model.stopped.status#"stopped") | ($model.stopped.stopped.reason#"requested") | ($model.pausedStatus#"paused"))
		$model.success:=False
	End if
	// C: hard termination from a fresh instance while running.
	$session:=cs.TranscribePsy2.Transcriber.new($target)
	$state:=$session.start(New object("model"; $request.model; "source"; "file"; "file"; $request.audio); Null)
	$model.terminateReady:=Smoke_wait($state; "ready"; 60)
	$model.terminate:=cs.TranscribePsy2.Transcriber.new($target).terminate(10)
	$model.terminated:=OB Copy($state)
	If ((Not($model.terminate.ok)) | ($state.status#"terminated") | Not($state.finished) | $session.isRunning())
		$model.success:=False
	End if
	If (Not($model.success))
		$report.success:=False
	End if
End if

$report.finished:=True
ON ERR CALL(HOST_PreviousHandler; ek local)
$statusFile.setText(JSON Stringify($report))
HOST_StatusFile:=Null
HOST_Phase:=""
HOST_PreviousHandler:=""
QUIT 4D
