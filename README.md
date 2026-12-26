# btcminer

Logiciel de minage BTC (Stratum V1) en C++17, avec :

- **SHA-256 / SHA-256d via OpenSSL** (`EVP_Q_digest` en OpenSSL 3.x, fallback `EVP_Digest` en 1.1.x)
- **Backend GPU OpenCL** chargé dynamiquement (`LoadLibrary` / `dlopen`) : aucun SDK requis, dégradation propre si absent
- **Hashrate CPU + GPU** calculés et affichés séparément (H/s → TH/s)
- **Compatibilité Windows / Linux** : sockets (Winsock2 / BSD), affinité CPU, priorité de thread, gestion d'erreurs OS regroupées dans `platform.hpp`
- **Stratum durci** : TLS `stratum+ssl` (OpenSSL), reconnexion auto avec backoff exponentiel, version rolling BIP320, corrélation part ↔ réponse, mi-state GPU
- **Dashboard web multi-machines** : températures CPU/GPU, puissance CPU/GPU, hashrate par machine, pause/stop/restart à distance, hashrate global

## Structure

```
CMakeLists.txt
config/miner.conf.example     # config key = value
kernels/sha256d_nonce.cl      # kernel OpenCL midstate (embeddé à la compilation)
include/btcminer/
  hash.hpp                    # sha256 / sha256d / mi-state (OpenSSL)
  job.hpp                     # header 80 octets, merkle, BIP320 (roll_version)
  stratum_client.hpp          # client Stratum V1 (TCP/TLS, JSON-RPC)
  miner.hpp                   # JobManager + workers CPU/GPU + pause/restart
  gpu_backend.hpp             # backend OpenCL (buffers résidents)
  opencl_api.hpp              # API OpenCL minimaliste, chargée à l'exécution
  nvml_api.hpp                # NVML dynamique : temp/puissance/utilisation GPU
  sensors.hpp                 # capteurs CPU (WMI/hwmon) + GPU (NVML)
  http_server.hpp             # serveur HTTP minimal (dashboard)
  http_client.hpp             # POST JSON (télémétrie --report-to)
  dashboard.hpp               # registre machines + file de commandes + page HTML
  platform.hpp                # abstractions Windows/Linux
  stats.hpp                   # compteurs hashrate (CPU/GPU, intervalle)
  json.hpp config.hpp logger.hpp util.hpp version.hpp
src/                          # implémentations (.cpp)
tests/test_hash.cpp           # vecteurs FIPS 180-2 + difficulté 1
tests/test_gpu.cpp            # croisement GPU/OpenSSL (skip si pas de GPU)
tests/fake_pool.py            # faux pool Stratum qui revérifie les parts (E2E)
```

## Build

### Windows (MSVC)

```powershell
# Dépendances : CMake, Visual Studio Build Tools, OpenSSL (winget)
winget install --id ShiningLight.OpenSSL.Dev -e --silent

cmake -S . -B build -G "Visual Studio 18 2026" -A x64 `
      -DOPENSSL_ROOT_DIR="C:/Program Files/OpenSSL-Win64"
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

### Linux

```bash
# Debian/Ubuntu : sudo apt install build-essential cmake libssl-dev ocl-icd-opencl-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

## Utilisation

```bash
btcminer --config config/miner.conf
btcminer --pool stratum.example.org:3333 --user VOTRE_WALLET --threads 4
btcminer --no-gpu                 # forcer CPU seul
btcminer --gpu-batch 2097152      # nonces par lancement de kernel

# TLS (stratum+ssl) — vérification du certificat par défaut
btcminer --pool stratum+ssl://pool.example.org:443 --user VOTRE_WALLET
btcminer --tls-no-verify          # pool avec certificat auto-signé
btcminer --no-version-rolling     # désactiver le version rolling BIP320
```

Sortie typée :

```
2026-12-26 12:00:00 [INFO ] GPU backend ready: NVIDIA / GeForce RTX (46 compute units)
2026-12-26 12:00:05 [INFO ] hashrate=1.24 GH/s (cpu=12.40 MH/s, gpu=1.23 GH/s, total=6200000000, accepted=12, rejected=0)
```

## Dashboard web

Architecture **push** : une machine héberge le dashboard, toutes les
machines (y compris l'hôte) pousse leurs mesures toutes les 3 s et
reçoivent la commande à exécuter dans la réponse HTTP — aucun port à ouvrir
sur les workers, ça traverse les NAT.

```bash
# Machine 1 (héberge le dashboard sur le port 8080)
btcminer --pool ... --user VOTRE_WALLET --dashboard 8080

# Machines 2..N (poussent leurs stats vers la machine 1)
btcminer --pool ... --user VOTRE_WALLET --report-to http://machine1:8080 --machine-id rig-2
```

Puis ouvrir `http://machine1:8080` :

- **Page d'accueil** : liste des machines qui minent pour l'adresse BTC
  définie (sélecteur d'adresse en cas de plusieurs portefeuilles),
  **hashrate global** et hashrate de l'adresse, parts acceptées/rejetées ;
- **Par machine** : hashrate total/CPU/GPU, **température CPU et GPU**,
  **puissance CPU (estimation : usage × TDP, `--cpu-tdp`) et GPU (NVML)**,
  charge CPU, statut (en minage / en pause / arrêtée / hors ligne), uptime ;
- **Actions** : pause, reprise, stop, restart par machine — la commande est
  livrée dans la réponse du prochain rapport (≤ 3 s).

Capteurs : **NVML** (temp/puissance/utilisation GPU NVIDIA, `nvml.dll` /
`libnvidia-ml.so.1` chargé dynamiquement — zéro SDK) et **WMI**
(`MSAcpi_ThermalZoneTemperature`) côté Windows / **hwmon** côté Linux pour
la température CPU. Une mesure indisponible s'affiche « n/a » sans jamais
casser le build ni le minage.

API : `GET /api/machines` (JSON), `GET /api/command?machine=ID&cmd=pause`,
`POST /api/report` (poussée des workers).

## État / roadmap

| État | Élément |
|------|---------|
| ✅ | SHA-256d OpenSSL + tests FIPS |
| ✅ | Job : merkle, header 80B, cible/difficulté |
| ✅ | Stratum V1 : subscribe/authorize/notify/set_difficulty/submit |
| ✅ | Workers CPU (affinité + priorité) et GPU (kernel OpenCL) |
| ✅ | Hashrate CPU/GPU, formatage unifié, tests `ctest` |
| ✅ | Windows (MSVC) et Linux (GCC/Clang) |
| ✅ | TLS `stratum+ssl` (handshake TLS 1.3 vérifié, `--tls-no-verify`) |
| ✅ | Reconnexion auto (backoff exponentiel 1 s → 60 s, `maintenance()`) |
| ✅ | BIP320 version rolling (`mining.configure` en 1ᵉʳ, masque `1fffe000`, 6ᵉ param. `mining.submit`) |
| ✅ | Midstate dans le kernel (3 → 2 compressions, GPU ~2× plus rapide) |
| ✅ | Buffers OpenCL résidents (allocés une fois dans `init()`) |
| ✅ | Corrélation réponse submit ↔ part (`map id→share` + watchdog) |
| ✅ | Fix : extranonce1 du `mining.subscribe` transmis au JobManager |
| ✅ | Fix : `prevhash` stratum remis dans l'ordre du header (swap par mot de 4) |
| ✅ | Fix : `version`/`nbits`/`ntime` hex strings des pools réels parsés |
| ✅ | Dashboard web multi-machines (push, capteurs, contrôle à distance) |

Validation : `ctest` (2/2), test E2E avec `tests/fake_pool.py` (le faux pool
revérifie chaque part soumise : merkle, prevhash, version bits — parts
acceptées), TLS testé en local avec certificat auto-signé, dashboard testé
avec 2 machines et les 4 commandes.

## Avertissement

Projet **éducatif**. Le minage BTC réel sur CPU/GPU est non rentable face aux
ASIC ; les parts sont soumises à un pool qui reste l'autorité sur la validité.
