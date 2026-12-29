# Base de connaissance rgkb

Ce dossier porte les notes partagees entre les utilisateurs du depot
(**versionnees**) et l'index de code, que chaque clone construit chez lui.

| Fichier | Role | Verite |
|---|---|---|
| `config.json` | perimetre de l'index, intention de hooks git | source |
| `config.local.json` | surcharges propres a une machine, **non versionne** | source |
| `notes.jsonl` | notes de connaissance ecrites par les humains et les agents | source |
| `files.jsonl` | fichiers indexes (chemin, langage, sha256, lignes) | derive |
| `symbols.jsonl` | definitions trouvees par ripgrep | derive |
| `graph.json` | aretes fichier vers symbole mentionne | derive |
| `manifest.json` | comptes et empreinte de l'index | derive |
| `index.sqlite` | cache de requete reconstruit depuis les fichiers texte | derive |

Les fichiers derives sont ignores par git (`.gitignore` a la racine) : les
reconstruire ne salit pas l'arbre de travail.

## Apres un clone

Construire l'index, une fois :

    python .claude/rgkb/rgkb.py index

Les hooks le tiennent ensuite a jour. Pour verifier la fraicheur :

    python .claude/rgkb/rgkb.py status

## En cas de conflit git

Seul `notes.jsonl` peut en avoir : une ligne par note. Garder les deux cotes,
puis relancer `index`.

## Hooks git

`config.json` porte la cle `hooks` : `off` (defaut), `auto` (post-merge et
post-rewrite) ou `commit` (plus pre-commit, qui reindexe et met .knowledge/ a
l'index avant chaque commit). Comme elle est versionnee, elle voyage avec le
depot : le premier `status` ou `index` d'un utilisateur qui vient de cloner
installe les hooks chez lui, sans qu'il ait rien a lancer.

    python .claude/rgkb/rgkb.py hooks install --with-commit   # active pour tous
    python .claude/rgkb/rgkb.py hooks status
    python .claude/rgkb/rgkb.py hooks remove                  # desactive pour tous

`RGKB_NO_HOOK=1 git pull` neutralise les hooks ponctuellement.

## Reglages propres a une machine

`config.local.json` (ignore par git, memes cles que `config.json`) est fusionne
par-dessus `config.json`. C'est la seule facon correcte de renseigner un chemin
absolu, par exemple si ripgrep n'est pas dans le PATH :

    {"rg_path": "C:/Users/moi/scoop/shims/rg.exe"}

Ne jamais mettre un chemin absolu dans `config.json` : il casserait la base pour
les autres utilisateurs du depot.
