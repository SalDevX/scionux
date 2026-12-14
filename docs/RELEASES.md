# Releases

How a Scionux ISO reaches people. Decided 2026-12-14 (the user's call); not set up yet: the domain is being bought.

## Where the files live

- **The ISO: Cloudflare R2,** a bucket served at the project's own domain (`download.<domain>` below). The ISO is about 5 GB and GitHub caps each release file under 2 GiB, so it can't be a release asset. R2 charges nothing for downloads (no egress fees), and its free tier covers 10 GB of storage and 10 million reads a month (checked 2026-12-14): two ISOs online at a time cost nothing, and anything past that is cents a month. The rest of Cloudflare's free hosting is meant for small files; R2 is the part built for this.
- **The release page: GitHub,** one release per ISO in `SalDevX/scionux`: the notes, `SHA256SUMS`, its signature, and the link to the ISO. Since the checksum and the signature come from GitHub, nobody has to trust the download host, and a copy of the ISO anywhere else can be checked the same way.
- **Signed with a key of the project's own,** not anyone's personal key: its user ID is "Scionux releases", with no email address. Its public half goes in the repository (`keys/scionux-release.asc`) and its fingerprint in the README. pacman checks repositories with GPG, so the same kind of key will sign the extras repository later.

Rejected: splitting the ISO into parts under 2 GiB on GitHub (every user would join them with `cat` before writing a USB stick, and the usual flashing tools take one file), SourceForge (its upload form stops at about 477 MB, and its limit for larger uploads couldn't be confirmed), and the Internet Archive as the main link (slow; it may keep old versions later).

## Once, by the user

Account steps, in the browser or the user's own terminal, so no secret passes through an agent or this repository.

1. **The domain,** through Cloudflare's registrar (sold at cost). Check at checkout that the owner's details are redacted from public lookups.
2. **R2:** turn it on (Cloudflare asks for a payment method, even for the free tier) and make a bucket, `scionux-releases`.
3. **The bucket's domain:** in the bucket's settings, connect the custom domain `download.<domain>`. Leave the `r2.dev` address off: it is meant for testing and is rate-limited.
4. **An API token** for that bucket alone, with object read and write. Cloudflare shows its access key ID and secret once, and the account's S3 endpoint, `https://<account-id>.r2.cloudflarestorage.com`.
5. **rclone,** in your own terminal: `rclone config`, a new remote named `scionux-r2`, type `s3`, provider `Cloudflare`, the key, the secret and the endpoint, ACL `private`, and `no_check_bucket = true` (a token for one bucket can't list or create buckets). The secret stays in `~/.config/rclone/rclone.conf`, which is never copied anywhere.
6. **The signing key:** `gpg --quick-generate-key "Scionux releases" ed25519 sign 2y`, with a passphrase only you know. Then `gpg --armor --export "Scionux releases" > keys/scionux-release.asc`, and its fingerprint (`gpg --fingerprint "Scionux releases"`) in the README. Keep a backup of the secret key offline; losing it means a new key and a note in the next release.

Once the domain is bought, it replaces `<domain>` here: it will be public anyway.

## Each release

The version is the ISO's build date (`iso_version` in the profile), as in `scionux-2026.12.14-x86_64.iso`.

1. **Build and test:** the ISO builds without errors, and in the VM the installer runs to the end, the installed system boots to the login screen, and the first login reaches the desktop.
2. **Checksum and signature,** in the build's output folder:
   ```sh
   sha256sum scionux-<version>-x86_64.iso > SHA256SUMS
   gpg --local-user "Scionux releases" --armor --detach-sign SHA256SUMS
   ```
3. **Upload** (rclone uploads large files in parts by itself):
   ```sh
   rclone copy --progress . scionux-r2:scionux-releases/iso/<version>/ \
     --include 'scionux-<version>-x86_64.iso' --include SHA256SUMS --include SHA256SUMS.asc
   ```
   A published file is never replaced: a fix is a new version.
4. **Check it from outside:** `curl -sI https://download.<domain>/iso/<version>/scionux-<version>-x86_64.iso` answers 200 with the ISO's size, and a download on another machine passes `gpg --verify SHA256SUMS.asc SHA256SUMS && sha256sum -c SHA256SUMS`.
5. **The GitHub release:**
   ```sh
   gh release create <version> --repo SalDevX/scionux --title "Scionux <version>" \
     --notes-file notes.md SHA256SUMS SHA256SUMS.asc
   ```
   The notes say what changed, link the ISO and say how to verify it (the two commands above, and the key's fingerprint).
6. **Retire the oldest:** two versions stay on R2, inside the free tier. An older one is removed with `rclone purge scionux-r2:scionux-releases/iso/<old version>/`; its release page and checksums stay on GitHub.

## Later

- **A torrent** with the R2 link as its web seed, once there are users: peers share the load, and R2 serves whoever has none.
- **A slim ISO with extras downloaded while installing** (discussed 2026-12-14): the big optional apps (ghidra and its Java, the second and third browsers, the office suite, the Electron apps, the 32-bit libraries) and the local models move to a checklist in Calamares (its `netinstall` and `packages` modules). The packages come from the repositories' dated snapshot for the ISO's build day, so they match the base. Scionux's own packages need a signed repository of their own, which can live in the same bucket (`repo/`) and also gives installed systems updates to them. The base stays a complete desktop with one browser, since some Macs have no network while installing, and the same checklist stays installable later. With R2 hosting the full ISO, this is no longer needed to fit GitHub.
