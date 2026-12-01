INCLUDE OSI.INC

DSegStart
PUBLIC D_2BE2	;the replay build's dumps read the seed (rpgame.h's RP_RAND_SEED)
D_2BE2	dw 1	;random seed 1
D_2BE4	dw 0	;random seed 2
DSegEnd

CSegStart	SEG_2B57_TEXT
	
;one step of the generator: seed (D_2BE4:D_2BE2) *= 65539; AX = the high word
randStep	PROC FAR	;2B57:0002
	MOV	CX,D_2BE2
	MOV	BX,CX
	MOV	AX,D_2BE4
	ADD	CX,CX
	RCL	AX,1
	ADD	CX,BX
	ADC	AX,D_2BE4
	ADD	AX,BX
	MOV	D_2BE2,CX
	MOV	D_2BE4,AX
	RET
randStep	ENDP

PUBLIC OSI_rand
OSI_rand	PROC FAR	;2B57:001F
	PUSH	BP
	MOV	BP,SP
	;--
	CALL	randStep
	;--
	MOV	BX,[BP+06]
	MOV	CX,[BP+08]
	CMP	BX,CX
	JNB	C_003D
	XCHG	BX,CX
C_003D:
	XOR	DX,DX
	SUB	BX,CX
	INC	BX
	JZ	C_0046
	DIV	BX
C_0046:
	ADD	DX,CX
	MOV	AX,DX
	POP	BP
	RET	4
OSI_rand	ENDP

PUBLIC OSI_randomize	;2B57:0044
OSI_randomize	PROC FAR	;2B57:0044
	PUSH	BP
	MOV	BP,SP
	;--
	MOV	AX,[BP+06]
	OR	AX,1
	MOV	D_2BE2,AX
	;--
	POP	BP
	RET	2
OSI_randomize	ENDP

CSegEnd	SEG_2B57_TEXT


;(Ultima VI has OSI_timeSeed here, in a second code segment: Savage Empire left it out)

END
