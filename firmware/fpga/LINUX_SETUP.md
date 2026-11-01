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
free and still supports Cyclone IV E. The stock project was last saved with
Quartus 14.1.1; any Lite release from 20.1 to 23.1 should work. The steps
below use 23.1std.1.

1. From Intel's FPGA download centre (Quartus Prime Lite Edition,
   23.1std.1, Linux, "Individual Files"), download:
   - `QuartusLiteSetup-23.1std.1.993-linux.run` (Quartus Prime, about 2 GB)
   - `cyclone-23.1std.1.993.qdz` (Cyclone IV device support)

   Put both files in the same folder. You don't need Questa or the other
   device packs. The install takes about 6 GB.
2. Install as your user, without sudo, into `~/intelFPGA_lite/23.1std`:

   ```bash
   chmod +x QuartusLiteSetup-23.1std.1.993-linux.run
   ./QuartusLiteSetup-23.1std.1.993-linux.run --mode unattended --accept_eula 1 --installdir ~/intelFPGA_lite/23.1std
   ```

   The installer picks up the `.qdz` file in the same folder. Running it
   with `--accept_eula 1` accepts Intel's licence for you; leave that flag
   off to read the licence and accept it yourself.
3. Check:

   ```bash
   ~/intelFPGA_lite/23.1std/quartus/bin/quartus_sh --version
   ```

Lite needs no licence file. The build uses only the command-line tools
(`quartus_sh`, `quartus_map`, `quartus_fit`, `quartus_asm`, `quartus_sta`),
so no desktop session is needed.
