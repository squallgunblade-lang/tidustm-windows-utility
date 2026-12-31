# tidustm Windows Utility

Utility portable gratuite per Windows, senza installazione.  
Free portable Windows utilities, no installation required.

## Download

Scarica gli ZIP pronti dalla sezione **Releases** di questo repository.  
Download the ready-to-use ZIP files from this repository's **Releases** section.

## Sblocca Cartella

Trova i processi che bloccano una cartella e impediscono di rinominarla o eliminarla. Mostra processo, PID ed elemento bloccato, permette chiusura normale o terminazione controllata e protegge i processi critici di Windows.

Finds the processes locking a folder and preventing it from being renamed or deleted. It shows the process, PID and locked item, supports normal closing or controlled termination, and protects critical Windows processes.

Video: https://www.youtube.com/watch?v=QGtZNlUSYy4

## Sblocca Disco USB

Trova i processi che impediscono la rimozione sicura di un disco esterno USB o di una chiavetta. Rileva file aperti, programmi avviati dal disco e cartelle di lavoro sul disco; permette chiusura controllata, espulsione sicura e, come ultima possibilità, scollegamento forzato con doppia conferma.

Finds the processes preventing safe removal of an external USB drive or flash drive. It detects open files, programs running from the drive and working directories on the drive; it supports controlled closing, safe ejection and, as a last resort, forced disconnection with double confirmation.

## Sicurezza / Safety

- I programmi sono portable e non richiedono installazione.
- I processi critici di Windows non vengono terminati.
- Terminare un processo può far perdere il lavoro non salvato.
- Lo scollegamento forzato di un disco USB può danneggiare dati in scrittura: usalo solo come ultima possibilità.
- Gli eseguibili non sono firmati digitalmente, quindi Windows SmartScreen può mostrare un avviso alla prima apertura.

- The programs are portable and require no installation.
- Critical Windows processes are not terminated.
- Terminating a process can cause unsaved work to be lost.
- Forcibly disconnecting a USB drive can damage data being written: use it only as a last resort.
- The executables are not digitally signed, so Windows SmartScreen may show a warning the first time they run.

## Codice sorgente / Source code

- `sblocca-cartella/` — codice C++ / Win32 di Sblocca Cartella
- `sblocca-disco-usb/` — codice C++ / Win32 di Sblocca Disco USB
- `tools/make_icons.py` — genera le icone dei due programmi

Il codice è pubblicato per consultazione. Nessuna licenza di riutilizzo è concessa salvo diversa indicazione scritta del proprietario.

The source code is published for inspection. No reuse licence is granted unless the owner states otherwise in writing.
