//%attributes = {"invisible":true}
// Deliberately slow host callback: must not block protocol parsing.
#DECLARE($event : Object)
DELAY PROCESS(Current process; 15)
Smoke_record("slow"; $event)
