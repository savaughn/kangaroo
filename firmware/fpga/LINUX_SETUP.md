# Linux build machine setup

The Quartus build runs on the Linux PC (`linux-host.local`,
192.168.x.x). The Mac drives it over SSH.

## 1. SSH server and the Mac's key

On the Linux PC (Ubuntu/Debian; on Fedora use `dnf install openssh-server`
and `systemctl enable --now sshd`):

```bash
sudo apt install -y openssh-server
sudo systemctl enable --now ssh
mkdir -p ~/.ssh && chmod 700 ~/.ssh
```

Then append the Mac's public key. On the Mac, `cat ~/.ssh/id_ed25519.pub`
prints one line starting `ssh-ed25519`. Add that line to
`~/.ssh/authorized_keys` on the Linux PC and run
`chmod 600 ~/.ssh/authorized_keys`.

Check from the Mac:

```bash
ssh <linux-user>@linux-host.local 'uname -a; df -h ~'
```

## 2. Quartus Prime Lite

The project targets an EP4CE6F17C8 (Cyclone IV E). Quartus Prime Lite is
free and still supports Cyclone IV E. The stock project was last saved
with Quartus 14.1.1. Intel's old download links now return 404, and the
tools moved to Altera's site. Altera's site blocks scripted downloads, so
download the files in a browser on the Linux PC:

1. Open
   <https://www.altera.com/downloads/fpga-development-tools/quartus-prime-lite-edition-design-software-version-25-1-linux>
   (Lite 25.1std, Linux; 23.1 or 24.1 work the same way). Under
   "Individual Files", download:
   - `QuartusLiteSetup-25.1std.0.1129-linux.run` (Quartus Prime)
   - `cyclone-25.1std.0.1129.qdz` (Cyclone IV and Cyclone 10 LP device
     support)

   Put both in `~/Downloads`. You don't need Questa or the other device
   packs.
2. Install as your user, without sudo:

   ```bash
   cd ~/Downloads && chmod +x QuartusLiteSetup-*-linux.run
   ./QuartusLiteSetup-25.1std.0.1129-linux.run --mode unattended --accept_eula 1 --installdir ~/intelFPGA_lite/25.1std
   ```

   The installer picks up the `.qdz` in the same folder. Running it with
   `--accept_eula 1` accepts Intel's licence for you; leave that flag off
   to read and accept it yourself.
3. Check: `~/intelFPGA_lite/25.1std/quartus/bin/quartus_sh --version`

Lite needs no licence file. The build uses only the command-line tools
(`quartus_sh`, `quartus_map`, `quartus_fit`, `quartus_asm`, `quartus_sta`),
so no desktop session is needed.
