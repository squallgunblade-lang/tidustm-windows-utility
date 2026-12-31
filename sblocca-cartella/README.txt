SBLOCCA CARTELLA 1.0
====================

A cosa serve
------------
Trova i programmi/processi che stanno usando una cartella o i file al suo
interno, compresi quelli che hanno la cartella come cartella di lavoro,
così puoi chiuderli e poi rinominare o eliminare la cartella.

Come si usa
-----------
1. Apri SbloccaCartella.exe.
2. Premi "Sfoglia..." e scegli la cartella, oppure trascinala nella finestra.
3. L'analisi parte da sola. Puoi anche premere "Analizza" o "Aggiorna analisi".
4. Nella lista vedi processo, PID ed elemento bloccato.
5. Seleziona una o più righe:
   - "Chiudi normalmente" chiede al programma di chiudersi e ti lascia salvare.
   - "Termina selezionati" forza la chiusura dei processi selezionati.
   - "Termina tutti" forza la chiusura di tutti i processi trovati.
6. Dopo la chiusura l'analisi viene aggiornata automaticamente.
7. Se la cartella è libera, puoi usare "Rinomina cartella" oppure
   "Sposta nel Cestino".

Funzioni extra
--------------
- "Tasto destro: aggiungi" aggiunge al menu del tasto destro sulle cartelle
  la voce "Sblocca con Sblocca Cartella". Se sposti l'eseguibile in un'altra
  posizione, rimuovi e riaggiungi la voce.
- "Come amministratore" serve se Windows risponde "Accesso negato".
- Doppio clic su una riga: apre Esplora file sulla posizione dell'elemento
  bloccato.

Attenzione
----------
- La terminazione forzata può far perdere il lavoro non salvato.
- I processi critici di Windows non vengono terminati, per non bloccare il PC.
- Se un servizio Windows blocca la cartella, il programma prova a fermare
  quel servizio invece di terminare il processo di sistema che lo ospita.
- Se termini Esplora file, desktop e barra delle applicazioni possono
  sparire per qualche secondo; il programma lo riavvia se Windows non lo
  fa da solo.
- Se SbloccaCartella.exe si trova dentro la cartella da rinominare/eliminare,
  spostalo prima sul Desktop o in un'altra cartella.
- Il programma non è firmato digitalmente: alla prima apertura Windows
  SmartScreen potrebbe mostrare un avviso. Se il file è quello ricevuto da
  Muse, scegli "Ulteriori informazioni" e poi "Esegui comunque".
