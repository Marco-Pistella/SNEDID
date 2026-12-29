;	PRAMIN - Dump of the 1 MiB PRAMIN window (700000h-7FFFFFh) to PRAMIN.BIN
;
;	Use:	PRAMIN.COM io_base	(I/O base in hexadecimal, e.g. PRAMIN E000)
;	Build:	TASM PRAMIN.ASM /m /w2
;		TLINK PRAMIN.OBJ /t
;	Errorlevel:	0 = OK
;			1 = missing or invalid parameter
;			2 = cannot create the file
;			3 = write error or disk full
;			4 = error while closing the file

	.386
	CODE SEGMENT PARA PUBLIC USE16 'CODE'
	ASSUME	CS:CODE,DS:CODE,ES:CODE,SS:CODE
	ORG	100h

;	--------DOS--------
	DOS_INTERRUPT					EQU	21h
	DOS_FUNC_DISPLAY_STRING				EQU	9h
	DOS_FUNC_CREATE_FILE				EQU	3Ch
	DOS_ATTRIBUTE					EQU	0h
	DOS_FUNC_CLOSE_FILE				EQU	3Eh
	DOS_FUNC_WRITE_FILE				EQU	40h
	DOS_FUNC_DELETE_FILE				EQU	41h
	DOS_FUNC_END_PROGRAM				EQU	4Ch
	DOS_ReturnValue					EQU	0h
	DOS_OFFSET_INIT_ARGS				EQU	81h
	DOS_CARRIAGE_RETURN				EQU	0Dh
	DOS_TAB						EQU	9h
;	--------HARDWARE--------
	HW_DWORD_SHIFT					EQU	2h
;	--------NVIDIA--------
	NVIDIA_PRAMIN_START				EQU	700000h
	NVIDIA_PRAMIN_END				EQU	800000h
	NVIDIA_IO_ADDRESS				EQU	8h
	NVIDIA_IO_DATA_DIFF				EQU	4h
	NVIDIA_IO_BASE_ALIGN				EQU	0Fh
;	--------PRAMIN--------
	PRAMIN_BUFFER_SIZE				EQU	8000h
	PRAMIN_UPPER_CASE				EQU	0DFh
	PRAMIN_ERROR_PARAMETER				EQU	1h
	PRAMIN_ERROR_CREATE				EQU	2h
	PRAMIN_ERROR_WRITE				EQU	3h
	PRAMIN_ERROR_CLOSE				EQU	4h

	SAVID	PROC

start_code:
	cld
	mov	ds: word ptr [dos_message_pointer],OFFSET dos_message_01
	mov	ds: byte ptr [pramin_errorlevel],PRAMIN_ERROR_PARAMETER
	call	Get_IO_Base
	jc	exit_with_print

;	BP = address port, the data port follows it

	lea	bp,ds: word ptr [bx + NVIDIA_IO_ADDRESS]
	mov	ds: word ptr [dos_message_pointer],OFFSET dos_message_02
	mov	ds: byte ptr [pramin_errorlevel],PRAMIN_ERROR_CREATE
	mov	ah,DOS_FUNC_CREATE_FILE
	mov	cx,DOS_ATTRIBUTE
	mov	dx,OFFSET pramin_file_name
	int	DOS_INTERRUPT
	jnc	file_created
exit_with_print:
	mov	ah,DOS_FUNC_DISPLAY_STRING
	mov	dx,ds: word ptr [dos_message_pointer]
	int	DOS_INTERRUPT
	mov	ah,DOS_FUNC_END_PROGRAM
	mov	al,ds: byte ptr [pramin_errorlevel]
	int	DOS_INTERRUPT
file_created:
	xchg	ax,bx

;	Each block of the window is read a doubleword at a time into void_buffer and then
;	written to the file. The I/O base is 16 byte aligned, so adding to DL is enough
;	to move from the address port to the data port

	mov	ds: word ptr [dos_message_pointer],OFFSET dos_message_03
	mov	ds: byte ptr [pramin_errorlevel],PRAMIN_ERROR_WRITE
	mov	esi,NVIDIA_PRAMIN_START
next_block:
	mov	di,OFFSET void_buffer
	mov	cx,PRAMIN_BUFFER_SIZE SHR HW_DWORD_SHIFT
loop_get_block:
	mov	eax,esi
	mov	dx,bp
	out	dx,eax
	add	dl,NVIDIA_IO_DATA_DIFF
	insd
	add	esi,4h
	loop	loop_get_block
	mov	ah,DOS_FUNC_WRITE_FILE
	mov	cx,PRAMIN_BUFFER_SIZE
	mov	dx,OFFSET void_buffer
	int	DOS_INTERRUPT
	jc	write_failed

;	With a full disk CF is clear, but AX is less than CX

	cmp	ax,cx
	jne	write_failed
	cmp	esi,NVIDIA_PRAMIN_END
	jne	next_block
	mov	ds: word ptr [dos_message_pointer],OFFSET dos_message_04
	mov	ds: byte ptr [pramin_errorlevel],PRAMIN_ERROR_CLOSE
	mov	ah,DOS_FUNC_CLOSE_FILE
	int	DOS_INTERRUPT
	jc	exit_with_print
	mov	ax,(DOS_FUNC_END_PROGRAM SHL 8h) + DOS_ReturnValue
	int	DOS_INTERRUPT

;	Close and delete the incomplete dump

write_failed:
	mov	ah,DOS_FUNC_CLOSE_FILE
	int	DOS_INTERRUPT
	mov	ah,DOS_FUNC_DELETE_FILE
	mov	dx,OFFSET pramin_file_name
	int	DOS_INTERRUPT
	jmp	exit_with_print

	SAVID	ENDP

;#INPUT#######################################################################
;
;	DS = CS, DF = 0
;
;#OUTPUT######################################################################
;
;	CF = 1: The I/O base is missing or invalid
;	CF = 0: BX = I/O base
;	AX, CX, SI = Changed
;
;#COMMENT#####################################################################
;
;	Read the hexadecimal I/O base from the command line, which ends with CR.
;	E000, e000, E000h and 0E000h are accepted, with blanks or tabs around.
;	The base must not be 0, must not exceed FFFFh and must be 16 byte aligned
;
;#############################################################################

Get_IO_Base	proc	near

	mov	si,DOS_OFFSET_INIT_ARGS
	xor	bx,bx
	xor	cx,cx
skip_blank:
	lodsb
	cmp	al,' '
	je	skip_blank
	cmp	al,DOS_TAB
	je	skip_blank
loop_hex_digit:
	mov	ah,al
	sub	ah,'0'
	cmp	ah,9h
	jbe	add_hex_digit
	mov	ah,al
	and	ah,PRAMIN_UPPER_CASE
	sub	ah,'A'
	cmp	ah,5h
	ja	end_hex_digits
	add	ah,0Ah
add_hex_digit:

;	With BX above 0FFFh one more digit would exceed FFFFh

	test	bh,0F0h
	jne	invalid_io_base
	shl	bx,4h
	or	bl,ah
	inc	cx
	lodsb
	jmp	loop_hex_digit
end_hex_digits:
	jcxz	invalid_io_base

;	Optional h suffix

	mov	ah,al
	and	ah,PRAMIN_UPPER_CASE
	cmp	ah,'H'
	jne	check_tail
	lodsb
check_tail:
	cmp	al,DOS_CARRIAGE_RETURN
	je	check_io_base
	cmp	al,' '
	je	next_tail
	cmp	al,DOS_TAB
	jne	invalid_io_base
next_tail:
	lodsb
	jmp	check_tail
check_io_base:
	test	bx,bx
	je	invalid_io_base
	test	bl,NVIDIA_IO_BASE_ALIGN
	jne	invalid_io_base
	clc
	ret
invalid_io_base:
	stc
	ret

Get_IO_Base	endp

;	Messages and data

dos_message_01:
	DB	'Usage: PRAMIN io_base   (hexadecimal, e.g. PRAMIN E000)',0Dh,0Ah,'$'
dos_message_02:
	DB	'Error: cannot create PRAMIN.BIN',0Dh,0Ah,'$'
dos_message_03:
	DB	'Error: write failed or disk full',0Dh,0Ah,'$'
dos_message_04:
	DB	'Error: cannot close PRAMIN.BIN',0Dh,0Ah,'$'
pramin_file_name:
	DB	'PRAMIN.BIN',0h
dos_message_pointer:
	DW	0h
pramin_errorlevel:
	DB	0h

end_code:

void_buffer:

	CODE ENDS
	END	SAVID
