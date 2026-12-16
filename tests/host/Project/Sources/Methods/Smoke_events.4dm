//%attributes = {"invisible":true}
// Copies and clears the recorded events.
#DECLARE()->$events : Collection
$events:=New collection
If (Storage.smoke#Null)
	Use (Storage.smoke)
		$events:=Storage.smoke.copy()
		Storage.smoke.clear()
	End use
End if
