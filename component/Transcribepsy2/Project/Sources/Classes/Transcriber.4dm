// cs.TranscribePsy2.Transcriber: continuous TranscribePsy2 transcription.
//
//   $t:=cs.TranscribePsy2.Transcriber.new(Is Windows ? "Windows-x64" : "macOS-universal")
//   $state:=$t.start({model: $gguf}; {onFinal: Formula(...)})
//   ...
//   $t.stop()
//
// One running session = one transcribepsy2-cli process = one loaded model,
// hosted by worker "TranscribePsy2.<epoch>" (SystemWorker callbacks need an
// event loop). Host formulas run on worker "TranscribePsy2.callbacks.<epoch>"
// so slow host code never blocks stdout parsing. See Documentation/Classes/Transcriber.md.

property _cli : cs._CLI
property _state : Object

Class constructor($target : Text)
	This._cli:=cs._CLI.new("transcribepsy2-cli"; $target)
	This._state:=Null

// ----------------------------------------------------------------- one-shot --

Function version()->$result : Object
	$result:=This._decode(This._cli.execute(New collection("--version")); "")

Function devices()->$result : Object
	$result:=This._decode(This._cli.execute(New collection("devices")); "devices")

Function permission($request : Boolean)->$result : Object
	var $arguments : Collection
	$arguments:=New collection("permission")
	If ($request)
		$arguments.push("--request")
	End if
	$result:=This._decode(This._cli.execute($arguments; Choose($request; 130; 30)); "permission")

Function check($options : Object)->$result : Object
	var $built : Object
	$built:=This._engineArguments("check"; $options; New collection("requireFit"; "timeout"))
	If (Not($built.ok))
		return $built
	End if
	If (Bool($options.requireFit))
		$built.arguments.push("--require-fit")
	End if
	$result:=This._decode(This._cli.execute($built.arguments; This._timeout($options; 120)); "check")

Function transcribeFile($audio : Variant; $options : Object)->$result : Object
	// Synchronous one-shot transcription of a WAV/FLAC/MP3 file.
	var $built; $path : Object
	$path:=This._path($audio; "audio")
	If (Not($path.ok))
		return $path
	End if
	$built:=This._engineArguments("transcribe"; $options; New collection("prewarm"; "timeout"))
	If (Not($built.ok))
		return $built
	End if
	$built.arguments.push("--wav"; $path.value)
	If (Bool($options.prewarm))
		$built.arguments.push("--prewarm")
	End if
	$result:=This._decode(This._cli.execute($built.arguments; This._timeout($options; 600)); "final")

// ---------------------------------------------------------------- sessions --

Function start($options : Object; $events : Object)->$state : Object
	var $built; $resolved; $line; $payload : Object
	var $key; $epoch : Text
	var $names : Collection
	If (This._state#Null)
		If (Not(This._state.finished))
			return This._failedState("already_running"; "This Transcriber already has an active session "+This._state.session)
		End if
	End if
	If ($events=Null)
		$events:=New object
	End if
	$names:=New collection("onReady"; "onStatus"; "onSpeech"; "onPartial"; "onFinal"; "onStats"; "onWarning"; "onError"; "onStopped")
	For each ($key; OB Keys($events))
		If ($names.indexOf($key)<0)
			return This._failedState("invalid_option"; "events."+$key+" is not a supported event; expected one of "+$names.join(", "))
		End if
		If (Value type($events[$key])#Is object)
			return This._failedState("invalid_option"; "events."+$key+" must be a Formula")
		End if
		If (Not(OB Instance of($events[$key]; 4D.Function)))
			return This._failedState("invalid_option"; "events."+$key+" must be a Formula")
		End if
	End for each
	$built:=This._serveArguments($options)
	If (Not($built.ok))
		return This._failedState($built.error.code; $built.error.message)
	End if
	$resolved:=This._cli.resolve()
	If (Not($resolved.ok))
		return This._failedState($resolved.error.code; $resolved.error.message)
	End if
	$epoch:=Lowercase(Generate UUID)
	$built.arguments.push("--session"; $epoch)
	$line:=cs._Process.new().commandLine($resolved.file; $built.arguments)
	If (Not($line.ok))
		return This._failedState($line.error.code; $line.error.message)
	End if
	$state:=New shared object("status"; "starting"; "cliState"; "starting"; "epoch"; $epoch; "session"; $epoch; \
		"error"; Null; "source"; $built.source; "backend"; ""; "ready"; Null; "utteranceCount"; 0; \
		"transcript"; ""; "partial"; ""; "partialId"; ""; "stats"; Null; "stopped"; Null; "lastWarning"; Null; \
		"warningCount"; 0; "errorCount"; 0; "callbackErrors"; 0; "lastCallbackError"; Null; "callbackRunning"; False; "callbackEvent"; ""; "pendingCallbacks"; 0; \
		"droppedCallbacks"; 0; "exitCode"; Null; "stderr"; ""; "finished"; False; "startedAt"; Timestamp)
	This._register($epoch)
	This._state:=$state
	$payload:=New object("command"; $line.command; "directory"; $resolved.file.parent.platformPath; \
		"stdinAudio"; $built.source="stdin"; "stopTimeout"; $built.stopTimeout)
	CALL WORKER("TranscribePsy2."+$epoch; "_TranscriberWorker"; "start"; $state; $payload; $events)

Function stop($wait : Real)->$state : Object
	// Graceful: the CLI flushes the open utterance, emits its finals and exits.
	// $wait > 0 blocks the caller up to $wait seconds for the session to finish.
	This._post("stop"; Null)
	If ($wait>0)
		This._wait($wait)
	End if
	$state:=This.getStatus()

Function flush()
	This._post("flush"; Null)

Function pause()
	This._post("pause"; Null)

Function resume()
	This._post("resume"; Null)

Function feed($pcm : 4D.Blob)
	// source "stdin" only: raw PCM in the format selected by options.pcmFormat.
	This._post("feed"; $pcm)

Function terminate($wait : Real)->$result : Object
	// Immediate termination without a final-transcript guarantee. On an instance
	// without an active session (for example a fresh instance in On Exit) this
	// terminates every session started by this component. Waits up to $wait
	// seconds (default 5) and succeeds when nothing is left running.
	var $epoch : Text
	var $epochs : Collection
	var $deadline : Real
	If ($wait<=0)
		$wait:=5
	End if
	If (This.isRunning())
		$epochs:=New collection(This._state.epoch)
	Else
		$epochs:=This._registered()
	End if
	For each ($epoch; $epochs)
		CALL WORKER("TranscribePsy2."+$epoch; "_TranscriberWorker"; "kill"; New object("epoch"; $epoch); Null; Null)
	End for each
	$deadline:=Milliseconds+($wait*1000)
	While ((This._remaining($epochs)>0) & (Milliseconds<$deadline))
		DELAY PROCESS(Current process; 3)
	End while
	$result:=New object("ok"; This._remaining($epochs)=0; "requested"; $epochs.length; "remaining"; This._remaining($epochs))

Function isRunning()->$running : Boolean
	If (This._state#Null)
		$running:=Not(This._state.finished)
	End if

Function getStatus()->$status : Object
	If (This._state=Null)
		$status:=New object("status"; "idle"; "finished"; True; "error"; Null)
	Else
		$status:=OB Copy(This._state)
	End if

Function getStats()->$stats : Object
	// Latest stats frame; also asks a running session for a fresh one.
	This._post("get_stats"; Null)
	If (This._state#Null)
		If (This._state.stats#Null)
			$stats:=OB Copy(This._state.stats)
		End if
	End if

Function getTranscript()->$text : Text
	If (This._state#Null)
		$text:=This._state.transcript
	End if

Function clearTranscript()
	If (This._state#Null)
		Use (This._state)
			This._state.transcript:=""
		End use
	End if

// --------------------------------------------------------------- internals --

Function _post($operation : Text; $data : Variant)
	If (This.isRunning())
		CALL WORKER("TranscribePsy2."+This._state.epoch; "_TranscriberWorker"; $operation; This._state; $data; Null)
	End if

Function _wait($seconds : Real)
	var $deadline : Real
	$deadline:=Milliseconds+($seconds*1000)
	While (This.isRunning() & (Milliseconds<$deadline))
		DELAY PROCESS(Current process; 3)
	End while

Function _register($epoch : Text)
	Use (Storage)
		If (Storage.TranscribePsy2_sessions=Null)
			Storage.TranscribePsy2_sessions:=New shared object
		End if
	End use
	Use (Storage.TranscribePsy2_sessions)
		Storage.TranscribePsy2_sessions[$epoch]:=True
	End use

Function _registered()->$epochs : Collection
	$epochs:=New collection
	If (Storage.TranscribePsy2_sessions#Null)
		$epochs:=OB Keys(Storage.TranscribePsy2_sessions)
	End if

Function _remaining($epochs : Collection)->$count : Integer
	var $epoch : Text
	If (Storage.TranscribePsy2_sessions#Null)
		For each ($epoch; $epochs)
			If (Storage.TranscribePsy2_sessions[$epoch]#Null)
				$count+=1
			End if
		End for each
	End if

Function _failedState($code : Text; $message : Text)->$state : Object
	$state:=New shared object("status"; "failed"; "finished"; True; "epoch"; ""; "session"; "")
	Use ($state)
		$state.error:=New shared object("code"; $code; "message"; $message)
	End use

Function _timeout($options : Object; $default : Integer)->$seconds : Integer
	$seconds:=$default
	If ($options#Null)
		If ((Value type($options.timeout)=Is real) | (Value type($options.timeout)=Is longint))
			$seconds:=$options.timeout
		End if
	End if

Function _path($value : Variant; $name : Text)->$result : Object
	// Text path (POSIX on macOS, platform path on Windows) or 4D.File that must exist.
	var $file : 4D.File
	Case of
		: (Value type($value)=Is text)
			If ($value="")
				return This._invalid("options."+$name+" must not be empty")
			End if
			If (Is Windows)
				$file:=File($value; fk platform path)
			Else
				If (Position("/"; $value; *)#1)
					return This._invalid("options."+$name+" must be an absolute POSIX path on macOS, got "+$value)
				End if
				$file:=File($value; fk posix path)
			End if
		: (Value type($value)#Is object)
			return This._invalid("options."+$name+" must be Text or 4D.File")
		: (OB Instance of($value; 4D.File))
			$file:=$value
		Else
			return This._invalid("options."+$name+" must be Text or 4D.File")
	End case
	If (Not($file.exists))
		$result:=New object("ok"; False; "error"; New object("code"; Choose($name="model"; "model_not_found"; "file_open_failed"); \
			"message"; "options."+$name+" does not exist: "+Choose(Is Windows; $file.platformPath; $file.path)))
		return $result
	End if
	$result:=New object("ok"; True; "value"; $file)

Function _invalid($message : Text)->$result : Object
	$result:=New object("ok"; False; "error"; New object("code"; "invalid_option"; "message"; $message))

Function _engineArguments($command : Text; $options : Object; $extra : Collection)->$result : Object
	// Shared engine options for check / transcribe: model, backend, language, threads, logLevel.
	var $known : Collection
	var $key : Text
	var $model; $checked : Object
	If ($options=Null)
		return This._invalid("options.model is required")
	End if
	$known:=New collection("model"; "backend"; "language"; "threads"; "logLevel").combine($extra)
	For each ($key; OB Keys($options))
		If ($known.indexOf($key)<0)
			return This._invalid("options."+$key+" is not a supported option for "+$command)
		End if
	End for each
	$model:=This._path($options.model; "model")
	If (Not($model.ok))
		return $model
	End if
	$result:=New object("ok"; True; "arguments"; New collection($command; "--model"; $model.value))
	$checked:=This._options($options; New object("backend"; "--backend"; "language"; "--language"; "logLevel"; "--log-level"); \
		New object("threads"; "--threads"); New object; $result.arguments)
	If (Not($checked.ok))
		return $checked
	End if
	For each ($key; New collection("requireFit"; "prewarm"))
		If ($options[$key]#Null)
			If (Value type($options[$key])#Is boolean)
				return This._invalid("options."+$key+" must be a Boolean")
			End if
		End if
	End for each
	If ($options.timeout#Null)
		If (((Value type($options.timeout)#Is real) & (Value type($options.timeout)#Is longint)))
			return This._invalid("options.timeout must be a number of seconds")
		End if
		If (($options.timeout<1) | ($options.timeout>86400))
			return This._invalid("options.timeout must be from 1 to 86400 seconds, got "+String($options.timeout))
		End if
	End if

Function _options($options : Object; $texts : Object; $integers : Object; $numbers : Object; $arguments : Collection)->$result : Object
	// Strictly typed option -> CLI flag mapping; no silent coercion.
	var $key : Text
	For each ($key; OB Keys($texts))
		If ($options[$key]#Null)
			If (Value type($options[$key])#Is text)
				return This._invalid("options."+$key+" must be Text")
			End if
			$arguments.push($texts[$key]; $options[$key])
		End if
	End for each
	For each ($key; OB Keys($integers))
		If ($options[$key]#Null)
			If ((Value type($options[$key])#Is real) & (Value type($options[$key])#Is longint))
				return This._invalid("options."+$key+" must be an integer")
			End if
			If ($options[$key]#Int($options[$key]))
				return This._invalid("options."+$key+" must be an integer, got "+String($options[$key]; "&xml"))
			End if
			$arguments.push($integers[$key]; String($options[$key]; "&xml"))
		End if
	End for each
	For each ($key; OB Keys($numbers))
		If ($options[$key]#Null)
			If ((Value type($options[$key])#Is real) & (Value type($options[$key])#Is longint))
				return This._invalid("options."+$key+" must be a number")
			End if
			$arguments.push($numbers[$key]; String($options[$key]; "&xml"))
		End if
	End for each
	$result:=New object("ok"; True)

Function _serveArguments($options : Object)->$result : Object
	var $known : Collection
	var $key : Text
	var $model; $file; $checked : Object
	var $source : Text
	If ($options=Null)
		return This._invalid("options.model is required")
	End if
	$known:=New collection("model"; "source"; "device"; "file"; "filePace"; "pcmFormat"; "language"; "backend"; "threads"; \
		"vad"; "vadThresholdDb"; "vadMarginDb"; "vadHangoverMs"; "vadPreRollMs"; "minUtteranceMs"; "maxUtteranceMs"; \
		"partialIntervalMs"; "maxQueueMs"; "statsIntervalMs"; "logLevel"; "prewarm"; "requireFit"; "stopTimeout")
	For each ($key; OB Keys($options))
		If ($known.indexOf($key)<0)
			return This._invalid("options."+$key+" is not a supported option")
		End if
	End for each
	$model:=This._path($options.model; "model")
	If (Not($model.ok))
		return $model
	End if
	$source:="mic"
	If ($options.source#Null)
		If (Value type($options.source)#Is text)
			return This._invalid("options.source must be Text")
		End if
		$source:=$options.source
	End if
	$result:=New object("ok"; True; "source"; $source; "stopTimeout"; 30; "arguments"; New collection("serve"; "--model"; $model.value))
	If ($options.file#Null)
		$file:=This._path($options.file; "file")
		If (Not($file.ok))
			return $file
		End if
		$result.arguments.push("--file"; $file.value)
	End if
	$checked:=This._options($options; \
		New object("source"; "--source"; "device"; "--device"; "filePace"; "--file-pace"; "pcmFormat"; "--pcm-format"; \
		"language"; "--language"; "backend"; "--backend"; "vad"; "--vad"; "logLevel"; "--log-level"); \
		New object("threads"; "--threads"; "vadHangoverMs"; "--vad-hangover-ms"; "vadPreRollMs"; "--vad-pre-roll-ms"; \
		"minUtteranceMs"; "--min-utterance-ms"; "maxUtteranceMs"; "--max-utterance-ms"; "partialIntervalMs"; "--partial-interval-ms"; \
		"maxQueueMs"; "--max-queue-ms"; "statsIntervalMs"; "--stats-interval-ms"); \
		New object("vadThresholdDb"; "--vad-threshold-db"; "vadMarginDb"; "--vad-margin-db"); $result.arguments)
	If (Not($checked.ok))
		return $checked
	End if
	If ($options.prewarm#Null)
		If (Value type($options.prewarm)#Is boolean)
			return This._invalid("options.prewarm must be a Boolean")
		End if
		If (Not($options.prewarm))
			$result.arguments.push("--no-prewarm")
		End if
	End if
	If ($options.requireFit#Null)
		If (Value type($options.requireFit)#Is boolean)
			return This._invalid("options.requireFit must be a Boolean")
		End if
		If ($options.requireFit)
			$result.arguments.push("--require-fit")
		End if
	End if
	If ($options.stopTimeout#Null)
		If ((Value type($options.stopTimeout)#Is real) & (Value type($options.stopTimeout)#Is longint))
			return This._invalid("options.stopTimeout must be a number of seconds")
		End if
		If (($options.stopTimeout<1) | ($options.stopTimeout>3600))
			return This._invalid("options.stopTimeout must be from 1 to 3600 seconds, got "+String($options.stopTimeout; "&xml"))
		End if
		$result.stopTimeout:=$options.stopTimeout
	End if

Function _decode($result : Object; $kind : Text)->$decoded : Object
	// NDJSON reply. $kind "" decodes the --version reply {"protocol":1,"version":...}.
	var $payload : Variant
	var $previous; $line; $text : Text
	var $lines : Collection
	var $valid : Boolean
	var $parseErrors : Collection
	var CLI_LastErrors : Collection
	If (Not($result.ok))
		$payload:=This._parseLine($result.stdout)
		If (Value type($payload)=Is object)
			If (Value type($payload.kind)=Is text)
				If (($payload.kind="error") & (Value type($payload.code)=Is text))
					$result.error:=New object("code"; $payload.code; "message"; String($payload.message); "process"; $result.error)
				End if
			End if
		End if
		return $result
	End if
	// Leading lines may only be warning frames (for example backend_fallback);
	// the last line is the result.
	$lines:=Split string($result.stdout; Char(10); sk ignore empty strings)
	If ($lines.length=0)
		$lines.push("")
	End if
	$line:=$lines.pop()
	For each ($text; $lines)
		$payload:=This._parseLine($text)
		$valid:=False
		If (Value type($payload)=Is object)
			If (Value type($payload.kind)=Is text)
				$valid:=($payload.kind="warning") & (Value type($payload.code)=Is text)
			End if
		End if
		If (Not($valid))
			$result.ok:=False
			$result.error:=New object("code"; "invalid_protocol"; "message"; "CLI response lines before the result must be warning frames")
			return $result
		End if
		If ($result.warnings=Null)
			$result.warnings:=New collection
		End if
		$result.warnings.push($payload)
	End for each
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	$payload:=JSON Parse($line)
	ON ERR CALL($previous; ek local)
	$parseErrors:=CLI_LastErrors
	CLI_LastErrors:=Null
	If (($parseErrors#Null) | (Value type($payload)#Is object))
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "CLI response must be a JSON object"; "details"; $parseErrors)
		return $result
	End if
	If ((Value type($payload.protocol)#Is real) & (Value type($payload.protocol)#Is longint))
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "Unsupported CLI protocol version")
		return $result
	End if
	If ($payload.protocol#1)
		$result.ok:=False
		$result.error:=New object("code"; "invalid_protocol"; "message"; "Unsupported CLI protocol version")
		return $result
	End if
	If ($kind="")
		If (Value type($payload.version)#Is text)
			$result.ok:=False
			$result.error:=New object("code"; "invalid_protocol"; "message"; "CLI version response must contain a Text version")
			return $result
		End if
	Else
		If (Value type($payload.kind)#Is text)
			$result.ok:=False
			$result.error:=New object("code"; "invalid_protocol"; "message"; "CLI response must contain a Text kind")
			return $result
		End if
		If ($payload.kind#$kind)
			$result.ok:=False
			$result.error:=New object("code"; "invalid_protocol"; "message"; "Expected a "+$kind+" frame, got "+$payload.kind)
			return $result
		End if
	End if
	$result.value:=$payload
	$decoded:=$result

Function _parseLine($text : Text)->$payload : Variant
	// First line of $text as JSON, or Null when it does not parse.
	var $previous; $line : Text
	var CLI_LastErrors : Collection
	$line:=$text
	If (Position(Char(10); $line; *)>0)
		$line:=Substring($line; 1; Position(Char(10); $line; *)-1)
	End if
	If ($line="")
		return Null
	End if
	$previous:=Method called on error(ek local)
	CLI_LastErrors:=Null
	ON ERR CALL("_CaptureError"; ek local)
	$payload:=JSON Parse($line)
	ON ERR CALL($previous; ek local)
	If (CLI_LastErrors#Null)
		$payload:=Null
	End if
	CLI_LastErrors:=Null
