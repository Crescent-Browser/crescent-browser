# France: encryption declaration for Crescent Mobile for iOS

Status: **prepared, not filed.** Written 2026-12-18. Nothing here has been sent to ANSSI or to Apple.
Goal: make Crescent Mobile available on the French App Store from the next release (after 1.0).

This is a working document, not legal advice. Anything marked **verify** was not confirmed against the
primary text (ANSSI's website refused automated access, so the decree's annexes were not read here).

## 1. What Apple asks

Apple's table (App Store Connect help, "Export compliance documentation for encryption"):

| The app's encryption | Document Apple wants |
| --- | --- |
| Only what is inside Apple's operating system | none |
| An industry-standard algorithm that Apple's OS does not provide | the French encryption declaration |
| Proprietary algorithms not accepted by IEEE, IETF or ITU | the French declaration and a US CCATS |

Apple adds that the French declaration is needed only if the app is distributed on the App Store in
France. Apple also says France controls Secure Storage, Secure Communications and Security Anti-Virus
apps, with Banking and Medical exempt.

1.0 was submitted with the answer "no encryption beyond the OS" and with France answered No. Changing
that for France means answering the other way and uploading a declaration (section 5).

## 2. What France asks (verify with ANSSI or a lawyer)

- Using cryptography in France is free. **Supplying** a means of cryptology into France needs a prior
  declaration to ANSSI, unless it only does authentication or integrity, or falls in the exemptions in
  Annex 1 of décret n° 2007-663 (loi 2004-575 art. 30; décret 2007-663 art. 3).
- The declaration is due at least one month before the operation. If ANSSI does not object within the
  period, the operation may go ahead; ANSSI can also issue an attestation (the document Apple wants).
- The online procedure is "Déclaration relative à un moyen de cryptologie" (démarche n° 127585 on
  demarche.numerique.gouv.fr). A search result said the online form was still in development; the form
  on ANSSI's site (arrêté du 29 janvier 2015) is the fallback. **Verify which one is live.**
- Attachments listed on the démarche page: a general presentation of the company; a Kbis extract under
  three months old or the foreign equivalent; the commercial brochure of the means; its technical
  brochure, with the user manual and administrator guide if they exist. These are written for
  companies. **There is no company here (the owner is a solo developer).** The supplier is then the
  person who sells the app, which is the name on the Apple Developer account. Nothing read here says
  an individual cannot declare, but the page does not say what replaces the Kbis. **Ask ANSSI** (see
  section 5, step 2) before filing.
- The "mass-market" (grand public) classification exists for categories 1 and 2 of Annex 2 and matters
  mainly for export. **Verify** whether to ask for it. Our reading is that it is not needed to supply
  the app in France.
- **Verify** whether an Annex 1 exemption already covers the app. If one does, no declaration is needed,
  and the answer to Apple changes accordingly.

## 3. Facts about the app's cryptography (checked in this repo, 2026-12-18)

- **No third-party crypto library** in the iOS app: no OpenSSL, BoringSSL, libsodium or CryptoSwift.
  The only vendored C library in the iOS package is libwebp (image encoding).
- **Web pages:** HTTPS and TLS come from Apple's WebKit and URLSession. The app implements no TLS.
- **Primitives** come from Apple's CryptoKit and Security frameworks, through the `CryptoProvider` table
  (`ios/Packages/CrescentCore/Sources/CrescentCore/CryptoProvider.swift`): SHA-256, HMAC-SHA-256,
  AES-GCM, ECDSA and ECDH on P-256, the system random number generator. The device key is a P-256 key
  in the Secure Enclave where the hardware has one, otherwise a Keychain key kept on this device.
- **What the app builds on them** (shared sync core, `native/core/sync/crypto.cc`, specified in
  `packages/protocol/SPEC.md`): HKDF-SHA256 (RFC 5869) and HPKE base mode (RFC 9180, DHKEM(P-256,
  HKDF-SHA256), HKDF-SHA256, AES-128-GCM). No proprietary algorithm.
- **Purpose:** end-to-end encryption of the user's own Spaces, pinned pages, tabs and saved page copies
  between their own devices, over their own Wi-Fi or Tailscale network:
  - each change is sealed with AES-256-GCM under a key derived by HKDF-SHA256 from a vault key
    (SPEC 3.1, 3.2) and signed with ECDSA P-256 / SHA-256;
  - saved page copies use their own random AES-256-GCM key;
  - the vault key reaches a new device wrapped with HPKE (SPEC 4.3);
  - pairing uses a 128-bit one-time secret with HKDF-SHA256 and HMAC-SHA-256 (SPEC 9).
- Keys are made on the user's devices and never go to Crescent Cloud. The user cannot change the
  algorithms or key sizes. There is no encryption of the user's files outside this sync.
- The Crescent account sign-in happens on a web page in an in-app Safari view (Apple's TLS); the app
  keeps only a session token in the Keychain.
- **Not in scope:** the desktop browser (Chromium and BoringSSL) is a separate product with its own
  position. This document covers the iOS app only.
- The app is free, has no ads, and is sold from stock to the public through the App Store.

## 4. Technical description to attach (English, then French)

Keep both in step. Fill the bracketed company details yourself.

### English

**Product:** Crescent Mobile (Crescent Browser for iOS), version 1.x, bundle ID `com.crescentbrowser.ios`.
**Supplier:** [full name of the person who sells the app on the Apple Developer account, postal
address, country, email]. An individual developer, not a company. Distributed free of charge through the
Apple App Store to the general public.

**Function of the cryptography.** The app is a web browser. Its only cryptographic function of its own
is to keep a user's browsing organisation (Spaces, pinned pages, tabs, saved page copies) confidential
and authentic while it is synchronised between that user's own devices. Web traffic is protected by
HTTPS/TLS supplied by the iOS operating system.

**Algorithms and key sizes.**

| Use | Algorithm | Key size |
| --- | --- | --- |
| Encrypting synchronised changes and saved page copies | AES-GCM | 256 bits |
| Key derivation | HKDF with SHA-256 (RFC 5869) | 256-bit output |
| Wrapping a vault key for a new device | HPKE base mode (RFC 9180): DHKEM(P-256, HKDF-SHA256), HKDF-SHA256, AES-128-GCM | P-256; 128-bit AEAD |
| Signing changes and authenticating devices | ECDSA, P-256, SHA-256 | 256 bits |
| Device pairing | HMAC-SHA-256 with HKDF-derived key | 256 bits; 128-bit one-time secret |
| Hashing and identifiers | SHA-256 | |
| Random numbers | the operating system's random number generator | |

**Implementation.** All cryptographic operations call Apple's CryptoKit and Security frameworks. The
app contains no other cryptographic library and no proprietary algorithm. The protocol is published in
the project's repository (`packages/protocol/SPEC.md`), with test vectors including those of RFC 9180.

**User access.** The user cannot choose or replace algorithms or keys. The keys are generated on the
user's devices; the encryption is not a general-purpose facility for encrypting arbitrary data or for
communicating with third parties.

### Français

**Produit :** Crescent Mobile (Crescent Browser pour iOS), version 1.x, identifiant `com.crescentbrowser.ios`.
**Fournisseur :** [nom complet de la personne qui vend l'application sur le compte Apple Developer,
adresse postale, pays, courriel]. Développeur individuel, et non une société. Distribué gratuitement au
grand public par l'intermédiaire de l'App Store d'Apple.

**Fonction de la cryptologie.** L'application est un navigateur web. Sa seule fonction cryptographique
propre est de garder confidentielle et authentique l'organisation de navigation d'un utilisateur
(Espaces, pages épinglées, onglets, copies enregistrées de pages) pendant sa synchronisation entre les
propres appareils de cet utilisateur. Le trafic web est protégé par HTTPS/TLS, fourni par le système
d'exploitation iOS.

**Algorithmes et longueurs de clés.**

| Usage | Algorithme | Taille de clé |
| --- | --- | --- |
| Chiffrement des modifications synchronisées et des copies de pages | AES-GCM | 256 bits |
| Dérivation de clés | HKDF avec SHA-256 (RFC 5869) | sortie de 256 bits |
| Transmission d'une clé de coffre à un nouvel appareil | HPKE, mode de base (RFC 9180) : DHKEM(P-256, HKDF-SHA256), HKDF-SHA256, AES-128-GCM | P-256 ; AEAD 128 bits |
| Signature des modifications et authentification des appareils | ECDSA, P-256, SHA-256 | 256 bits |
| Appairage des appareils | HMAC-SHA-256 avec clé dérivée par HKDF | 256 bits ; secret à usage unique de 128 bits |
| Condensats et identifiants | SHA-256 | |
| Nombres aléatoires | générateur du système d'exploitation | |

**Mise en œuvre.** Toutes les opérations cryptographiques font appel aux frameworks CryptoKit et
Security d'Apple. L'application ne contient aucune autre bibliothèque cryptographique ni aucun
algorithme propriétaire. Le protocole est publié dans le dépôt du projet (`packages/protocol/SPEC.md`),
avec des vecteurs de test, dont ceux de la RFC 9180.

**Accès de l'utilisateur.** L'utilisateur ne peut ni choisir ni remplacer les algorithmes ou les clés.
Les clés sont générées sur ses appareils ; ce chiffrement n'est pas un moyen d'usage général pour
chiffrer des données arbitraires ou communiquer avec des tiers.

## 5. Steps (the owner does these; each is outward-facing)

1. **Decide the product facts to state** in section 4 and read it once with the person who signs.
2. **Ask ANSSI first** (through the contact page on cyber.gouv.fr) what an individual with no company
   sends in place of the company presentation and the Kbis, and whether the app is exempt. Then **file**
   at least one month before France is switched on: the démarche (or the PDF form), with the section 4
   text, what ANSSI says to send for an individual, and a brochure. Save the filing receipt and, when
   it comes, the attestation (with its dossier number).
   **Or skip France.** Leaving France off in Pricing and Availability needs no declaration and no
   upload. Do that if the filing is not worth the work for now.
3. **Keep France off** the 1.0 availability until the attestation is in hand. (**Check** Pricing and
   Availability: 1.0 went out to 175 countries and the list was not read for France.)
4. **In App Store Connect, App Information > App Encryption Documentation > add (+):** choose the
   standard-algorithms option, answer Yes to availability in France, upload the attestation. Apple
   needs the app description and France ticked in availability first. Apple's review of a complete
   submission was reported as about two business days (secondary source, **verify**).
5. **When Apple approves,** it issues a compliance code. Then, in `ios/project.yml`, set
   `ITSAppUsesNonExemptEncryption` to `true` and `ITSEncryptionExportComplianceCode` to that code, so the
   per-build questionnaire stops. This also changes the decision recorded in issue #105 (the key was
   left unset on purpose), so settle that first. Add France to availability in the same release.
6. **Answer each build's questionnaire** the same way until step 5 is in a shipped build.

## 6. Open questions

- Is the declaration needed at all, or does an Annex 1 exemption apply? (ANSSI, or a lawyer.)
- Should the mass-market classification be requested?
- Does the US side change? The US export classification and any self-classification report are separate
  and are not covered here.
- What replaces the Kbis for an individual? In which country does the owner reside? (ANSSI.)
- **Name on the store.** The 1.0 version page's copyright line reads "Crescent Browser Inc". If no such
  company exists, change it to the owner's name or a trade name before it is shown to customers, and use
  the same name as supplier here.

Sources: Apple, "Export compliance documentation for encryption" and "Overview of export compliance"
(developer.apple.com/help/app-store-connect); ANSSI, "Contrôle relatif à un moyen de cryptologie" and
the démarche page; décret n° 2007-663 du 2 mai 2007; arrêté du 29 janvier 2015.
