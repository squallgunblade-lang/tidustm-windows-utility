SBLOCCA DISCO USB 1.0
=====================

Programma portable per Windows 10/11 a 64 bit.
Non richiede installazione.

A COSA SERVE
------------
Quando Windows dice che un disco esterno USB o una chiavetta è ancora in uso
e non permette la rimozione sicura, Sblocca Disco USB:

1. mostra i dischi rimovibili e i dischi collegati via USB;
2. analizza i file sul disco selezionato;
3. mostra processo, PID, elemento bloccato e dettagli;
4. rileva anche programmi che hanno una cartella del disco come cartella di
   lavoro e programmi avviati direttamente dal disco;
5. permette la chiusura normale o la terminazione controllata dei processi;
6. tenta l'espulsione sicura tramite Windows;
7. offre uno scollegamento forzato separato, con doppia conferma, per i casi
   in cui Windows resta bloccato.

COME USARLO
-----------
1. Collega il disco USB.
2. Avvia SbloccaDiscoUSB.exe da una cartella del PC, non dal disco da espellere.
3. Seleziona il disco corretto.
4. Premi "Analizza blocchi".
5. Chiudi normalmente i programmi trovati. Usa la terminazione solo se serve.
6. Premi "Espelli in sicurezza".
7. Scollega fisicamente il disco solo quando il programma conferma che puoi farlo.

ATTENZIONE ALLO SCOLLEGAMENTO FORZATO
-------------------------------------
"Forza scollegamento" può interrompere scritture in corso. Usalo solo come
ultima possibilità, dopo aver salvato e chiuso i programmi. In casi rari può
causare perdita o danneggiamento dei dati.

SICUREZZA
---------
- Il disco di sistema viene escluso.
- I processi critici di Windows non vengono terminati.
- Se il blocco dipende da un servizio Windows, il programma prova a fermare
  quel servizio invece di terminare il processo di sistema che lo ospita.
- Prima della terminazione viene controllato l'orario di avvio del processo,
  per evitare di chiudere un programma diverso se Windows ha riusato il PID.
- Il programma non è firmato digitalmente: SmartScreen potrebbe mostrare un
  avviso alla prima apertura. Se hai scaricato lo ZIP dalla pagina GitHub
  ufficiale del progetto, scegli "Ulteriori informazioni" e poi
  "Esegui comunque".

NOTE
----
L'analisi di un disco esterno molto grande può richiedere tempo. Puoi annullarla
in qualsiasi momento. Le cartelle di sistema "System Volume Information" e
"$RECYCLE.BIN" non vengono analizzate file per file.
