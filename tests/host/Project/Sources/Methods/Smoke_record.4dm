//%attributes = {"invisible":true}
// Host callback used by Smoke: records one delivered event in Storage.smoke.
#DECLARE($name : Text; $event : Object)
If (Storage.smoke#Null)
	Use (Storage.smoke)
		Storage.smoke.push(OB Copy(New object("name"; $name; "process"; Current process name; "frame"; $event); ck shared; Storage.smoke))
	End use
End if
