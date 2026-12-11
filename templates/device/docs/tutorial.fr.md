# Tutoriel : comprendre et tester l’intégration Perceval–QDMI {#perceval-tutorial-fr}

Ce guide explique l’implémentation présente dans ce dépôt, puis propose un parcours de
vérification progressif : tests C++ hors réseau, chaîne Client → driver → Device, installation
CMake, wheel Python, documentation et, en option, service cloud.

Sauf indication contraire, toutes les commandes partent de la **racine du dépôt** et utilisent
un shell POSIX, comme bash ou zsh. Les répertoires de construction et les environnements Python
sont distincts afin de pouvoir identifier ce que chaque vérification prouve.

## 1. Ce qui a été implémenté

QDMI fournit une interface C commune pour gérer des équipements quantiques. L’adaptateur
Perceval implémente son interface Device avec une bibliothèque partagée écrite en C++20.
Une application peut lui transmettre une requête Perceval JSON déjà construite, soumettre un
calcul, suivre son état et récupérer ses résultats.

Un profil photonique facultatif ajoute une interprétation logique des mesures : il décrit
explicitement quels modes représentent quels qubits. Le driver d’exemple permet d’accéder
à cette même bibliothèque au travers de l’API Client QDMI.

| Lot | Réalisation | Vérification principale |
| :--- | :--- | :--- |
| 1 | Contrat des paramètres, buffers, états et erreurs | Guide du contrat et tests Device |
| 2 | Transport, horloge et pauses injectables pour les tests | Runtime simulé, sans sockets ni délais réels |
| 3 | Validation et robustesse ; effet réel de `SHOTSNUM` | Tests des entrées, échéances, erreurs et ordre des setters |
| 4 | Profil dual rail, sites, opérations et conversions | Tests photonique et résultats |
| 5 | Transmission de la configuration par le driver | Tests Client → driver → Device et cloud facultatif |
| 6 | Installation, wheel, dépendances épinglées, CI et documentation | Consommateurs externes, environnements vierges et Doxygen |

Le programme soumis est du JSON Perceval, au format `QDMI_PROGRAM_FORMAT_CUSTOM1`.
La bibliothèque ne construit pas les expériences, ne compile pas QASM/QIR et ne reconstruit pas
de vecteur d’état. Le package Python localise les composants natifs ; il ne fournit pas de
méthodes Python pour soumettre un job.

### Les fichiers à lire

| Emplacement depuis la racine | Rôle |
| :--- | :--- |
| `templates/device/src/perceval_device.cpp` | Points d’entrée Device, sessions, jobs, validation et caches |
| `templates/device/src/runtime.hpp` et `runtime.cpp` | Requêtes HTTP, horloge monotone et pauses |
| `templates/device/src/photonic_model.cpp` | Validation et représentation du profil logique |
| `templates/device/src/result_conversion.cpp` | Décodage des mesures legacy et formats QDMI |
| `examples/driver/qdmi_example_driver.cpp` | API Client et chargement dynamique des devices |
| `templates/device/examples/submit_job.cpp` | Exemple complet d’accès Device direct |
| `templates/device/test/` | Tests natifs, intégration driver et vérification des installations |
| `templates/device/python/perceval/qdmi/` | Localisation des bibliothèques, headers et fichiers CMake |
| `.github/workflows/` | Compilation, tests, distribution et documentation en CI |

Le [contrat Device](contract.md) définit les comportements détaillés.
Le tutoriel générique situé dans `docs/tutorial.md` à la racine explique la création d’un
nouveau device QDMI ; le présent guide décrit le backend Perceval déjà implémenté.

## 2. Comprendre les deux parcours d’appel

~~~text
Application C/C++
  ├─ API Client QDMI → driver et chargement dynamique ─┐
  └─ Accès Device direct ────────────────────────────┤
                                                    ↓
                                          API Device PCVL_QDMI_*
                                                    ↓
                                                 Runtime
                                      ┌─────────────┴─────────────┐
                                      ↓                           ↓
                           libcurl et service Perceval    Réponses et horloge
                                (production)              simulées (tests)
~~~

**Accès Device direct.** L’application inclut `pcvl_qdmi/device.h`, lie la bibliothèque et
appelle les fonctions `PCVL_QDMI_*`. C’est le parcours de `submit_job.cpp`.

**Accès Client.** L’application inclut `qdmi/client.h` et `qdmi_example_driver.h`, lie
`qdmi::example_driver` et appelle `QDMI_*`. Le driver charge la bibliothèque Perceval et
transmet les appels à ses symboles préfixés. Les tests d’intégration couvrent ce parcours.
Le driver reste un composant du dépôt : il n’est pas livré dans la wheel Device.

### Attention aux paramètres CUSTOM

Les sélecteurs appartiennent à des interfaces différentes :

| Information | Session Client : préfixe `QDMI_SESSION_PARAMETER_` | Session Device : préfixe `QDMI_DEVICE_SESSION_PARAMETER_` |
| :--- | :--- | :--- |
| Token | `TOKEN` | `TOKEN` |
| URL du service | `CUSTOM1` | `BASEURL` |
| Nom de plateforme | `CUSTOM2` | `CUSTOM1` |
| Texte JSON du profil | `CUSTOM3` | `CUSTOM2` |

Ainsi, `CUSTOM2` côté Client désigne une plateforme, tandis que `CUSTOM2` côté Device désigne
un profil. Le paramètre de session n’a pas non plus le même sens que `QDMI_JOB_RESULT_CUSTOM2`.

## 3. Sessions, programmes et jobs

### Configurer une session

Le parcours Device suit cet ordre :

1. `PCVL_QDMI_device_initialize` ;
2. `PCVL_QDMI_device_session_alloc` ;
3. définition de `BASEURL`, `TOKEN`, `CUSTOM1` et éventuellement `CUSTOM2` ;
4. `PCVL_QDMI_device_session_init` ;
5. création et utilisation des jobs ;
6. libération des jobs, de la session, puis `PCVL_QDMI_device_finalize`.

L’URL doit être absolue, en HTTP/HTTPS, avec un hôte. Un préfixe de chemin est permis ;
les identifiants de connexion dans l’URL, query et fragment sont rejetés.
Le token et la plateforme sont obligatoires. L’initialisation valide ces valeurs localement :
elle ne vérifie pas encore l’autorisation du token ou l’existence de la plateforme.

Après initialisation, les valeurs de session sont figées. La session doit survivre à ses jobs.
Libérer un handle local ne déclenche pas l’annulation du calcul distant. Les appels utilisant un
même handle doivent être sérialisés ; le driver d’exemple exige aussi de sérialiser ses appels
entre sessions.

### Fournir le programme

Avec QDMI 1.4, `job_set_programs` reçoit **l’objet JSON complet**, champs externes à `payload`
compris :

~~~json
{
  "pcvl_version": "1.1.0",
  "payload": {
    "command": "sample_count",
    "experiment": "<experience Perceval serialisee et valide>",
    "max_shots": 1000,
    "max_samples": 100
  },
  "job_name": "tutoriel-qdmi"
}
~~~

Ce JSON illustre la structure : la valeur `experiment` doit être remplacée pour un calcul réel.
Le Device valide l’enveloppe, conserve les champs inconnus et ajoute la `platform_name` de la
session. Une plateforme contradictoire ou un `platform_id` au premier niveau est rejeté.
La validation métier de la commande et de l’expérience appartient au service.

`SHOTSNUM` attend un `size_t` strictement positif, avec une taille de `sizeof(size_t)`.
Il remplace `payload.max_shots`, que l’on configure le programme avant ou après lui.
Il laisse `max_samples` inchangé. Les limites présentes dans le JSON doivent elles-mêmes être
des entiers strictement positifs représentables.

Le programme et les paramètres du job ne peuvent être modifiés qu’à l’état `CREATED`.
Transmettre un tableau contenant une seule taille et un seul pointeur. Le calcul de la taille
inclut le NUL final :

~~~cpp
const size_t size = program.size() + 1;
const void *bytes = program.c_str();
const int status = PCVL_QDMI_device_job_set_programs(
    job, QDMI_PROGRAM_FORMAT_CUSTOM1, 1, &size, &bytes);
~~~

Vérifier `status` avant de soumettre. Le Device refuse plusieurs programmes
avec `QDMI_ERROR_NOTSUPPORTED`. `job_get_program` à l’index `0` restitue le JSON d’origine,
y compris après remplacement de `max_shots`. La requête soumise utilise une copie normalisée.

### Soumettre et suivre

| Action | Requête |
| :--- | :--- |
| Soumission | `POST /api/job` |
| État | `GET /api/job/status/{job_id}` |
| Résultat | `GET /api/job/result/{job_id}` |
| Annulation | `POST /api/job/cancel/{job_id}` |

La soumission réussit seulement si la réponse contient un `job_id` valide. Une nouvelle
soumission du même job est rejetée. Les états distants sont traduits ainsi :

| État distant | État QDMI |
| :--- | :--- |
| `waiting` | `QUEUED` |
| `running`, `suspended`, `cancel_requested` | `RUNNING` |
| `success`, `completed` | `DONE` |
| `canceled` | `CANCELED` |
| `error` | `FAILED` |

Les états terminaux observés sont mémorisés. `job_wait(job, timeout)` reçoit des **secondes** ;
zéro signifie sans échéance globale. Son échéance monotone couvre les requêtes HTTP et les
pauses. Un retour `QDMI_SUCCESS` indique qu’un état terminal a été atteint : il faut encore
vérifier que cet état est `DONE`.

L’annulation dispose d’un budget de dix secondes. L’acceptation du POST est suivie d’une
vérification du statut : le calcul peut terminer avant que l’annulation prenne effet.

### Les protections ajoutées

Les entrées, tailles, transitions d’état et réponses JSON sont validées. Les segments de chemin
sont échappés ; le runtime limite les protocoles à HTTP/HTTPS et conserve la vérification TLS.
Sous Linux, il utilise `SSL_CERT_FILE` si défini et non vide, sinon un bundle système disponible.
Un chemin de certificat explicitement invalide fait échouer la requête.

Les erreurs traversent l’ABI C sous forme de codes QDMI : `INVALIDARGUMENT` pour une entrée
invalide, `BADSTATE` pour un ordre d’appels incorrect, `NOTSUPPORTED` pour une capacité
indisponible, `PERMISSIONDENIED` pour HTTP 401/403, `TIMEOUT` pour une échéance dépassée,
`FATAL` pour une réponse distante malformée ou certaines erreurs de service.

## 4. Comprendre la correspondance photonique

Un mode optique n’est pas automatiquement un qubit. Le profil de l’adaptateur déclare une
interprétation **dual rail**, avec un photon réparti sur une paire ordonnée de modes :

| Occupation de la paire | Bit logique |
| :--- | :--- |
| `(1,0)` | `0` |
| `(0,1)` | `1` |

Le fichier `templates/device/examples/dual_rail_profile.json` fournit cet exemple complet :

~~~json
{
  "version": 1,
  "encoding": "dual_rail",
  "mode_count": 6,
  "qubits": [
    { "index": 7, "modes": [0, 1] },
    { "index": 12, "modes": [2, 3] }
  ],
  "ancillas": [{ "mode": 4, "photons": 1 }],
  "operations": [
    {
      "name": "rz",
      "qubits_num": 1,
      "parameters_num": 1,
      "sites": [[7], [12]],
      "fidelity": 0.99,
      "duration": 10
    }
  ],
  "duration_unit": "ns",
  "duration_scale_factor": 1.0
}
~~~

Il expose deux sites logiques, d’indices 7 et 12, malgré ses six modes. Le mode 4 doit contenir
exactement un photon ancilla ; le mode 5, non affecté, doit rester vide. Les bits suivent les
indices logiques croissants, bit de poids fort d’abord :

~~~text
Occupation : |1,0,0,1,1,0>
Site 7     : modes 0 et 1 → 0
Site 12    : modes 2 et 3 → 1
Résultat   : 01
~~~

L’indice logique 7 ne signifie donc pas « bit numéro 7 ». Les indices des modes doivent correspondre
exactement aux occupations reçues, notamment si un SDK a déjà retiré des modes herald.

Le profil fournit `QUBITSNUM`, les handles `SITES`, leurs indices et paires de rails, puis
`OPERATIONS` et leurs propriétés. Une opération déclare son nom, son arité, son nombre de
paramètres et ses tuples de sites autorisés. Fidélité et durée sont facultatives.
Les requêtes contrôlent les handles, tuples, arités et paramètres finis.
La `COUPLINGMAP` est l’union des tuples ordonnés explicitement déclarés pour les opérations
à deux qubits ; les arcs inverses ne sont pas ajoutés automatiquement.

Ces données sont des **déclarations de l’opérateur**. Déclarer `rz` ne compile pas une porte
et ne modifie pas l’expérience Perceval. Les valeurs d’exemple ne certifient aucune capacité réelle
d’une plateforme Quandela. `max_mode_count` ne devient jamais un nombre de qubits ;
`available_commands` ne devient jamais un jeu de portes.

Le profil est fourni comme texte JSON avant l’initialisation de la session, ou par le fournisseur
sous `specs.qdmi`. Le profil local prend priorité. La topologie résolue est figée pour la session,
avec des handles stables ; les jobs conservent leur interprétation du profil.
Sans profil compatible, après une éventuelle lecture réussie des métadonnées, les lectures de
topologie logique et conversions standard renvoient `QDMI_ERROR_NOTSUPPORTED` ; le programme JSON
et les résultats bruts restent utilisables. Une erreur réseau ou d’authentification pendant cette
lecture conserve son code d’erreur ; un profil fournisseur malformé donne `QDMI_ERROR_FATAL`.

## 5. Lire et convertir les résultats

`job_get_results` reçoit l’index du programme en deuxième argument. Utiliser `0` pour Perceval.
Un index hors limites donne `QDMI_ERROR_OUTOFRANGE`. Deux formats bruts sont disponibles :

| Sélecteur | Contenu |
| :--- | :--- |
| `QDMI_JOB_RESULT_CUSTOM1` | Texte JSON original de la réponse, validé comme objet |
| `QDMI_JOB_RESULT_CUSTOM2` | Chaîne `results` après décodage JSON |

`CUSTOM2` ne désérialise pas toutes les représentations Perceval. La conversion standard
comprend un sous-ensemble des formats **legacy** :

| Source | Histogramme | Shots dans l’ordre d’origine | Probabilités |
| :--- | :--- | :--- | :--- |
| `:PCVL:BSCount:` | Oui | Non | Empiriques |
| `:PCVL:BSSamples:` | Oui | Oui | Empiriques |
| `:PCVL:BSDistribution:` | Non | Non | Reçues du service |

Par exemple, avec le profil à six modes :

~~~text
:PCVL:BSCount:{|1,0,0,1,1,0>=2;|0,1,1,0,1,0>=3}
~~~

donne :

~~~text
HIST_KEYS                   "01,10"
HIST_VALUES                 [2, 3]
PROBABILITIES_SPARSE_KEYS    "01,10"
PROBABILITIES_SPARSE_VALUES  [0.4, 0.6]
PROBABILITIES_DENSE          [0, 0.4, 0.6, 0]
                              00  01   10  11
~~~

Les probabilités empiriques divisent par le **total observé**, ici cinq, et non par les shots
demandés. Des comptes ne permettent pas de retrouver l’ordre des shots ; une distribution ne
permet pas d’inventer des comptes. Les clés d’histogramme et sparse sont triées ; les tableaux
de valeurs suivent le même ordre.

Une occupation incompatible, une ancilla incorrecte ou une fuite hors du sous-espace logique
fait rejeter toute la conversion. Aucun événement n’est retiré silencieusement et les probabilités
reçues ne sont pas renormalisées. Les résultats bruts validés restent accessibles pour diagnostic.

Le wrapper legacy `:PCVL:zip:` est supporté, avec au plus quatre couches combinées JSON/compression
et 16 MiB par entrée/inflation. Les buffers standard sont limités à 64 MiB et les probabilités
denses à 20 qubits. Les archives modernes `pcvlar`, les résultats itérés, les états annotés et
les callbacks de désérialisation ne sont pas implémentés.

### Respecter les tailles des buffers

Le schéma QDMI est : demander la taille, allouer, puis lire. Les tailles sont en **octets** :

- les textes, programmes, clés séparées par des virgules et shots incluent un NUL final ;
- les comptes sont des tableaux de `size_t` et les probabilités des tableaux de `double`.

Une demande de taille avec `size_ret` non nul est une vraie lecture et peut contacter le service.
Une sonde avec sortie et `size_ret` tous deux nuls vérifie localement la prise en charge du
sélecteur. Pour les résultats, le job doit déjà être connu à l’état `DONE`.

## 6. Compiler et lancer la suite hors réseau

Préparer CMake ≥3.28, un compilateur C++20, libcurl ≥7.62 avec ses headers, zlib, et les
certificats CA sous Linux. Les tests utilisent GoogleTest 1.17.0 ; JSON est épinglé à 3.12.0.
Python ≥3.10 est nécessaire aux vérifications Python présentées plus loin.

~~~sh
cmake -S . -B build-tutorial \
  -DCMAKE_BUILD_TYPE=Release \
  -DWARNINGS_AS_ERRORS=ON \
  -DBUILD_QDMI_TESTS=ON \
  -DBUILD_QDMI_PERCEVAL_TESTS=ON \
  -DBUILD_QDMI_DOCS=OFF \
  -DBUILD_QDMI_PERCEVAL_DOCS=OFF \
  -DBUILD_QDMI_PERCEVAL_CLOUD_TESTS=OFF
cmake --build build-tutorial --config Release --parallel
ctest --test-dir build-tutorial -C Release \
  --output-on-failure --timeout 180 --no-tests=error
~~~

La première configuration peut télécharger les dépendances. **L’exécution de cette suite
ne requiert ni Internet ni compte cloud.** Les tests injectent les réponses HTTP, l’horloge et
les pauses : ils n’ouvrent aucun port réseau et ne passent pas réellement les délais simulés.
Une requête simulée inattendue fait échouer le scénario.

La configuration racine inclut la conformité QDMI 1.4 du Device Perceval, les tests de conversion
photonique, ceux du runtime et du driver, ainsi que les tests génériques du Device d’exemple.
Les cas qui exigent un job dans une session de démonstration en lecture seule sont sautés.
Utiliser `ctest -N` pour l’inventaire et consulter le motif de chaque saut.

### Exécuter un sous-ensemble

~~~sh
# Inventaire
ctest --test-dir build-tutorial -C Release -N

# Validation Device, photonique et conversions
ctest --test-dir build-tutorial -C Release \
  -R '^(PercevalDeviceTest|PhotonicDeviceTest|ResultConversion)\.' \
  --output-on-failure --no-tests=error

# Transport et compatibilité libcurl
ctest --test-dir build-tutorial -C Release -L runtime \
  --output-on-failure --no-tests=error

# Chargement dynamique, configuration et API Client
ctest --test-dir build-tutorial -C Release -L driver \
  --output-on-failure --no-tests=error
~~~

`ctest -L offline` ne sélectionne actuellement **pas toute la suite hors réseau** : les tests
Device, photonique et conversion ne portent pas ce label. Pour une validation complète, utiliser
la commande CTest sans filtre et garder la construction cloud désactivée.

### Première configuration entièrement déconnectée

`FETCHCONTENT_FULLY_DISCONNECTED=ON` empêche les téléchargements ; il suppose que les sources
existent déjà. Pour un nouveau répertoire de build, fournir explicitement leurs chemins :

~~~sh
cmake -S . -B build-tutorial-offline \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_QDMI_TESTS=ON \
  -DBUILD_QDMI_PERCEVAL_TESTS=ON \
  -DBUILD_QDMI_DOCS=OFF \
  -DBUILD_QDMI_PERCEVAL_DOCS=OFF \
  -DBUILD_QDMI_PERCEVAL_CLOUD_TESTS=OFF \
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
  -DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=/chemin/absolu/json-3.12.0 \
  -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/chemin/absolu/googletest-1.17.0
cmake --build build-tutorial-offline --config Release --parallel
ctest --test-dir build-tutorial-offline -C Release --output-on-failure --no-tests=error
~~~

Remplacer les chemins d’exemple. La racine réutilise le QDMI du dépôt. Un build standalone,
avec `-S templates/device`, nécessite aussi `FETCHCONTENT_SOURCE_DIR_QDMI` vers les sources
du commit épinglé `a980004460f8dc2cbadc4c745333ecf45ac99cc2`.
Les [dépendances](dependencies.md) détaillent le SHA256 et les overrides.

Une erreur CMP0170 indique des sources manquantes, pas un échec des tests.
Fournir les sources ou reconfigurer avec `-DFETCHCONTENT_FULLY_DISCONNECTED=OFF` si les
téléchargements sont permis. Construire seulement après une configuration réussie.

## 7. Tester le parcours Client → driver → Device

Le scénario central peut être lancé seul :

~~~sh
ctest --test-dir build-tutorial -C Release \
  -R '^PercevalDriverTest\.FullClientChainQueriesCapabilitiesAndRunsNormalizedJob$' \
  --output-on-failure --no-tests=error
~~~

Il utilise les fonctions publiques Client, le véritable driver et une bibliothèque Device de
test chargée dynamiquement. Cette bibliothèque contient l’implémentation réelle et un hook privé
pour injecter le runtime. Ce hook n’est pas exporté par la bibliothèque de production.

Le scénario vérifie la configuration, les sites et opérations, la normalisation du programme,
la transmission de cinq shots, la soumission, le polling puis les résultats :
`HIST_KEYS = "01,10"`, `HIST_VALUES = [2,3]` et `PROBABILITIES_DENSE = [0,0.4,0.6,0]`.
Il utilise son propre profil à quatre modes ; le profil à six modes de la section 4 est un autre
exemple d’encodage.

Pour une application réelle, `QDMI_CONF` désigne le fichier lu avant `QDMI_driver_init`.
Exemple Linux, dont les chemins sont à adapter :

~~~text
"./lib/libqdmi-perceval.so" PCVL "https://service.example.invalid" "sim:ma-plateforme" "./profils/dual_rail.json"
~~~

Sur macOS, employer le suffixe `.dylib`. Les chemins relatifs contenant un répertoire sont
résolus par rapport au fichier de configuration. Le fichier lui-même doit se trouver sous le
répertoire courant canonique ou le home existant de l’utilisateur.

L’URL, la plateforme et le profil sont des valeurs par défaut ; les paramètres Client de session
les remplacent. Le fichier de profil contient du JSON ; côté Client, `CUSTOM3` reçoit son
**contenu**, pas son chemin. Le token est transmis dans la session, pas dans le fichier de
configuration. Le [guide driver](driver.md) décrit les règles de quoting, de propriété et de nettoyage.

## 8. Vérifier une installation CMake indépendante

Après le build de la section 6 :

~~~sh
python3 templates/device/test/validate_install.py \
  --build-dir build-tutorial \
  --config Release \
  --work-dir /tmp/pcvl-tutoriel-install-check
~~~

Le répertoire `--work-dir` doit être nouveau ou vide. Le script installe les composants
`qdmi-perceval_Runtime` et `qdmi-perceval_Development`, déplace le préfixe d’installation,
vérifie l’absence de chemins du checkout/build dans les exports, puis construit trois
consommateurs externes : C, C++ et cible historique. Ils ne soumettent aucun job.

Ce test prouve que l’installation se consomme depuis l’extérieur du dépôt. Une simple compilation
interne ne vérifierait pas les headers exportés ou la relocalisation.

Dans une application CMake :

~~~cmake
find_package(qdmi-perceval 0.2 CONFIG REQUIRED)
add_executable(mon_application main.c)
target_link_libraries(mon_application PRIVATE qdmi-perceval::qdmi-perceval)
~~~

Inclure `<pcvl_qdmi/device.h>`. Configurer avec `CMAKE_PREFIX_PATH` vers le préfixe installé,
ou `qdmi-perceval_DIR` vers son répertoire exact `share/cmake/qdmi-perceval`.
L’alias historique `qdmi-perceval` reste disponible. Une installation native nécessite encore
les bibliothèques système compatibles ; la [distribution](distribution.md) fournit les commandes
d’installation manuelle des deux composants.

## 9. Construire et tester la wheel Python en environnement vierge

La wheel `qdmi-perceval` contient la bibliothèque Device, les headers, les fichiers CMake, les
notices et le module `perceval.qdmi`. Son tag `py3-none` décrit le wrapper Python ; le binaire
reste spécifique à une plateforme. Aucun SDK Python Perceval n’est requis.

Depuis la racine, préparer les dépendances de test dans un environnement séparé :

~~~sh
UV_PROJECT_ENVIRONMENT=/tmp/pcvl-tutoriel-locked-tests \
  uv sync --locked --project templates/device \
  --no-default-groups --group test --no-install-project
uv pip freeze --python /tmp/pcvl-tutoriel-locked-tests/bin/python \
  > /tmp/pcvl-tutoriel-test-requirements.txt
~~~

`--no-install-project` prépare les outils de test mais n’installe pas le module du projet.
La CI utilise uv 0.13.10. Le lock ne verrouille pas le compilateur, les bibliothèques système
ou tous les outils d’une construction isolée.

Dans un autre terminal, partir de la racine puis créer la SDist :

~~~sh
cd templates/device
uv lock --check
uv build --sdist --out-dir /tmp/pcvl-tutoriel-dist
~~~

Extraire le `qdmi_perceval-<version>.tar.gz` obtenu dans un nouveau répertoire extérieur au
checkout. Se placer dans la racine du projet **extrait**, puis exécuter :

~~~sh
uv build --wheel --out-dir /tmp/pcvl-tutoriel-wheels
python3 -m venv /tmp/pcvl-tutoriel-wheel-env
uv pip install --python /tmp/pcvl-tutoriel-wheel-env/bin/python \
  /chemin/absolu/vers/la-wheel.whl
uv pip install --python /tmp/pcvl-tutoriel-wheel-env/bin/python \
  --requirement /tmp/pcvl-tutoriel-test-requirements.txt

/tmp/pcvl-tutoriel-wheel-env/bin/python -m perceval.qdmi --version
/tmp/pcvl-tutoriel-wheel-env/bin/python -m perceval.qdmi --lib_path
/tmp/pcvl-tutoriel-wheel-env/bin/python -m perceval.qdmi --include_dir
/tmp/pcvl-tutoriel-wheel-env/bin/python -m perceval.qdmi --cmake_dir

python3 test/validate_wheel.py /chemin/absolu/vers/la-wheel.whl
/tmp/pcvl-tutoriel-wheel-env/bin/python test/validate_install.py \
  --cmake-dir "$(/tmp/pcvl-tutoriel-wheel-env/bin/python -m perceval.qdmi --cmake_dir)" \
  --work-dir /tmp/pcvl-tutoriel-wheel-consumer

cp -R test/python /tmp/pcvl-tutoriel-wheel-python-tests
cd /tmp
PATH="/tmp/pcvl-tutoriel-wheel-env/bin:$PATH" \
  /tmp/pcvl-tutoriel-wheel-env/bin/python -m pytest \
  /tmp/pcvl-tutoriel-wheel-python-tests
~~~

Remplacer les deux chemins de wheel par le fichier réellement produit et utiliser des répertoires
neufs. Exécuter ces vérifications sans `PYTHONPATH` pointant vers le checkout et sans installation
editable du projet.

Les vérifications ont des rôles distincts :

| Vérification | Ce qu’elle démontre |
| :--- | :--- |
| `uv lock --check` | Cohérence du lock avec les métadonnées du projet |
| `validate_wheel.py` | Contenu, tags et notices attendus de la wheel |
| Tests Python | Métadonnées, CLI et véritable ABI native via `ctypes` |
| `validate_install.py --cmake-dir` | Chargement et liaison depuis des consommateurs C/C++ externes |

Pour vérifier la découverte et l’exécution depuis MQT Core, suivre les
[instructions d’installation et de test](distribution.md#perceval-mqt-discovery).
Le test ouvre `perceval.default` depuis la wheel et soumet un job `CUSTOM1` à un service
sur `127.0.0.1`. Il contrôle la configuration, le nombre de shots et l’histogramme dual rail.

Un audit de contenu seul ne prouve pas que le chargeur trouve toutes les dépendances natives.
Une wheel locale utilise les bibliothèques du constructeur. La CI ajoute `auditwheel` sous Linux
et `delocate` sous macOS, puis teste le résultat réparé. Linux cible `manylinux_2_34` x86_64 ;
macOS cible Intel et ARM, avec un minimum 11.0. Les notices des bibliothèques embarquées et
les chemins de liaison CMake sont vérifiés. Windows et musl ne font pas partie des wheels CI.

## 10. Préparer le test cloud facultatif

Les sections précédentes ne soumettent aucun calcul distant. Le test cloud est séparé,
désactivé par défaut à la compilation et protégé par une seconde activation à l’exécution.

Revenir à la racine du dépôt :

~~~sh
cmake -S . -B build-tutorial-cloud \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_QDMI_TESTS=OFF \
  -DBUILD_QDMI_PERCEVAL_TESTS=OFF \
  -DBUILD_QDMI_PERCEVAL_DOCS=OFF \
  -DBUILD_QDMI_PERCEVAL_CLOUD_TESTS=ON
cmake --build build-tutorial-cloud --config Release \
  --target qdmi-perceval-cloud-test --parallel

# Quinze scénarios locaux avec données factices, sans connexion
ctest --test-dir build-tutorial-cloud -C Release \
  -R '^PercevalCloudPreflight$' --output-on-failure --no-tests=error
~~~

Pour préparer son propre cas, définir dans l’environnement :

| Variable | Contenu |
| :--- | :--- |
| `PCVL_BASE_URL` | URL réelle du service |
| `PCVL_TOKEN` | Token |
| `PCVL_PLATFORM_NAME` | Plateforme choisie |
| `PCVL_PAYLOAD_FILE` | Chemin vers une expérience JSON connue valide |
| `PCVL_PROFILE_FILE` | Facultatif : profil validé pour ces occupations et cette plateforme |
| `PCVL_CLOUD_TIMEOUT_SECONDS` | Facultatif : 1 à 3600, défaut 120 secondes |
| `PCVL_EXPECT_STANDARD_RESULTS` | Facultatif : `1` pour exiger les conversions, avec profil |

### Reproduire le test à un qubit {#perceval-cloud-dual-rail-example}

À la racine du dépôt, `experience.json` prépare un photon sur le premier rail et applique un
séparateur équilibré. Le programme appelle `sample_count`, avec un plafond de 100 tirs et une
demande de 20 échantillons. `dual_rail_profile_2_modes.json` associe les modes 0 et 1 à un seul
qubit logique. Le profil à six modes de la section 4 concerne une expérience à deux qubits.

Utiliser une plateforme qui prend en charge ce circuit et `sample_count`. L’exemple ci-dessous
utilise `sim:slos` si le token y a accès. Saisir le token dans le terminal, où la saisie est masquée.

~~~sh
export PCVL_BASE_URL='https://api.cloud.quandela.com'
export PCVL_PLATFORM_NAME='sim:slos'
export PCVL_PAYLOAD_FILE="$PWD/experience.json"
export PCVL_PROFILE_FILE="$PWD/dual_rail_profile_2_modes.json"

printf 'Token Quandela Cloud : '
IFS= read -rs PCVL_TOKEN
printf '\n'
export PCVL_TOKEN
~~~

Valider d’abord ses fichiers et options **sans initialiser le driver ni contacter le service** :

~~~sh
PCVL_RUN_CLOUD_TEST=1 PCVL_CLOUD_PREFLIGHT_ONLY=1 PCVL_EXPECT_STANDARD_RESULTS=1 \
  ctest --test-dir build-tutorial-cloud -C Release \
  -R '^PercevalCloud$' -V --no-tests=error
~~~

Attendre `Cloud-test preflight passed`. Le préflight contrôle l’URL, les fichiers, l’enveloppe, le
profil et les options. La plateforme vérifie la compatibilité de l’expérience et les droits du
token lors de l’appel distant. Sans opt-in et variables obligatoires, `PercevalCloud` est sauté
avec le code 77.

**La commande suivante soumet un vrai job et peut consommer des ressources du compte :**

~~~sh
PCVL_RUN_CLOUD_TEST=1 PCVL_CLOUD_PREFLIGHT_ONLY=0 PCVL_EXPECT_STANDARD_RESULTS=1 \
  ctest --test-dir build-tutorial-cloud -C Release \
  -R '^PercevalCloud$' -V --no-tests=error

unset PCVL_TOKEN
~~~

Le test traverse l’API Client et le driver. Il soumet une seule fois, attend `DONE`, valide les
résultats bruts et vérifie leur conversion en histogramme QDMI. Conserver l’identifiant affiché
après `Submitted cloud job`. L’option `-V` montre aussi les comptes des deux bits avant le message
de réussite. Voici un exemple de sortie obtenu avec le serveur simulé.

~~~text
QDMI histogram: 0=9, 1=11
Cloud test passed
~~~

Un bit absent de l’histogramme est affiché avec un compte de zéro. Pour comparer le résultat au
50/50 du circuit, calculer les proportions à partir du total des comptes reçus. Avec 20
échantillons, des comptes comme 9 et 11 sont compatibles avec un séparateur équilibré.

En cas d’erreur laissant le job potentiellement actif, le test tente une annulation bornée. Le
job ID reste utile pour un contrôle côté service. Le test ne réessaie pas automatiquement la
soumission.

## 11. Construire la documentation et comprendre la CI

Depuis la racine :

~~~sh
cmake -S templates/device -B build-tutorial-docs \
  -DBUILD_QDMI_PERCEVAL_DOCS=ON \
  -DBUILD_QDMI_PERCEVAL_TESTS=OFF \
  -DBUILD_QDMI_PERCEVAL_EXAMPLES=OFF \
  -DBUILD_QDMI_PERCEVAL_CLOUD_TESTS=OFF
cmake --build build-tutorial-docs --target qdmi_perceval_docs
~~~

Ouvrir `build-tutorial-docs/docs/html/index.html`. Doxygen ≥1.15 et le thème sont des dépendances
de construction. Les renvois Client sont préparés sur des copies de headers destinées à la
documentation ; les headers publics de l’ABI ne sont pas réécrits.
Les warnings Doxygen font échouer la construction.

La CI complète comporte onze jobs : quatre natifs, deux vérifications du lock Python
(3.10 et 3.14), trois distributions, Doxygen et le contrôle final `Check`. Elle couvre Linux
Debug/Release et macOS Intel/ARM. Les jobs de distribution construisent depuis une SDist hors du
checkout et exécutent les tests d’installation. Sur Linux x86_64 et macOS ARM, ils exécutent
aussi la démo MQT Core depuis la wheel réparée, avec un serveur sur `127.0.0.1`. Les jobs natifs
exécutent le préflight cloud hors réseau et excluent le test cloud réel.

Un push sur `perceval-qdmi-integration` déclenche la CI. Pour la lancer manuellement, ouvrir
le workflow `Perceval CI` dans GitHub Actions, choisir `Run workflow` et sélectionner cette branche.
Avec un CLI GitHub authentifié sur le fork :

~~~sh
gh workflow run ci.yml --repo cmarsone/QDMI-Perceval \
  --ref perceval-qdmi-integration
gh run list --repo cmarsone/QDMI-Perceval \
  --branch perceval-qdmi-integration --workflow ci.yml --limit 5
# Remplacer RUN_ID par l’identifiant de la nouvelle exécution :
gh run watch RUN_ID --repo cmarsone/QDMI-Perceval --exit-status
~~~

Vérifier le SHA du commit, les onze jobs et le contrôle final. Un job ARM annulé avant acquisition
d’un runner, sans aucune étape, n’a pas testé le code ; une relance peut être nécessaire.
Un échec de compilation ou de test doit être examiné dans ses logs.
La production d’artefacts en CI n’effectue aucune publication de package ou de documentation.

## 12. Diagnostiquer un échec et poursuivre le développement

| Symptôme | Vérification à effectuer |
| :--- | :--- |
| CMP0170 ou sources FetchContent absentes | Fournir les sources de dépendances ou autoriser leur acquisition |
| `build.ninja` ou Makefile absent | Corriger la configuration CMake avant de construire |
| `BADSTATE` | Relire l’ordre session/job et l’état courant |
| `NOTSUPPORTED` pour la topologie | Fournir un profil compatible ; vérifier le sélecteur |
| `NOTSUPPORTED` pour une conversion | Vérifier sérialisation legacy, modes, encodage, ancillas et type de résultat demandé |
| `FATAL` pendant une conversion | Chercher une sérialisation malformée, des nombres invalides ou une masse de probabilités invalide |
| `INVALIDARGUMENT` sur un buffer | Vérifier les tailles en octets, `sizeof` et le NUL final pour les textes |
| `OUTOFRANGE` en lisant un résultat | Configurer le programme, puis utiliser l’index `0` |
| `PERMISSIONDENIED` sur une requête | Vérifier token et autorisations de la plateforme |
| `wait` réussit mais aucun résultat | Lire le statut terminal : `FAILED` et `CANCELED` terminent aussi l’attente |
| `PercevalCloud` est sauté | Vérifier les deux opt-ins et les variables obligatoires |
| Wheel importable mais erreur de chargement natif | Exécuter `ctypes` et consommateurs CMake ; vérifier dépendances et architecture |

Pour une évolution, commencer par le comportement attendu et un scénario de régression à la
couche concernée. Une nouvelle correspondance photonique appartient au modèle explicite ; un
nouveau format de résultats au convertisseur ; une nouvelle option Client doit être transmise
par le driver puis couverte dans la chaîne complète. Répéter ensuite les vérifications
d’installation si les exports, dépendances ou chemins changent.

Les références complémentaires sont le [contrat](contract.md), le [guide driver](driver.md),
les [dépendances](dependencies.md), la [distribution](distribution.md) et les
[consignes de contribution](contributing.md).
