# Settings

A window with the endings of documents, such as `.TXT`, and the program that opens each. [The file browser](../KFiles/README.md) uses this list when you open a document.

It is `/system/settings.exe` in ROM. Choose **Settings** in the cup menu. If it is open already, its window comes to the front.

- **Add** (Ctrl+N) asks for an ending of 1 to 3 characters, then for the program. If the ending is already there, its program is replaced.
- **Change** (Ctrl+O, Enter or a double click) chooses another program.
- **Remove** (Ctrl+D or Delete) forgets the program. Files asks again the next time you open such a document.

You can choose any EXE or APP. It gets the path of the document as its argument, so it must be a program that opens what it is given, such as KonaEdit. `EXE` and `APP` can't be added, because they are programs themselves.

The list is kept in the flash of the machine, not on the card, as [settings](../../docs/settings.md) with names like `open.TXT`. `kset` shows and changes the same ones from the shell. Paths can have up to 64 characters.

Everything is in [main.c](src/main.c). [The test](../../tests/ui/associate.py) works through both programs with keys.
