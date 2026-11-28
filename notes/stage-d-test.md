# Stage C and D: the payload probe and the XNU jump

Two boot images come out of the `qcomloader-payload` workflow. Both carry the real XNU kernel as
the `XNUP` payload (built from the msm8996-support branch). Neither writes the phone's storage.

## qcomloader-boot-c.img — the probe (no jump)

Reads the payload at 0x80080000+0x40000, finds the kernel entry, walks its Mach-O. What the log shows:

```
payload: magic=50554e58 size=10f3790
payload kernel: 10f37xx bytes at 00800cxxx
macho: magic=feedfacf ncmds=xx
vm_lo=fffffff004004000 vm_hi=fffffff00xxxxxxx entry_va=fffffff007xxxxxx
```

- `payload: magic=50554e58` → the payload is there and readable;
- `payload kernel: ...` → the kernel entry was found;
- `macho: magic=feedfacf ... vm_lo=... entry_va=...` → the XNU image parses; the entry is what stage D jumps to.

## qcomloader-boot.img — stage D (loads and jumps)

```
stage D: loading XNU, phys_base=000000930000000 win=1835008000
seg fffffff004004000 -> 0000009300400000 m 001b0000 f 001b0000
... (one line per segment)
search XNULDRST in 0000009300000000..0000009301xxxxxx
return slot at 0000009300xxxxxx checkpoint 50 slide f79...
xnu: kern_hi=... dt_pa=... ba_pa=... entry_va=...
jumping to 0000009300xxxxxx
```

Then one of:

| The log's next line | Meaning |
| --- | --- |
| `--- XNU returned: reason=0 ... ---` followed by XNU's own log, then `--- end of the XNU log ---` | **XNU booted to checkpoint 50 and returned its log** — the port's decisive result |
| `--- XNU returned: reason=1 ... ---` | XNU took an early exception: the ESR/ELR/FAR after it say where |
| nothing after `jumping to` | XNU hung before returning: the 64 s watchdog resets the phone, and the log stops at `jumping to` |
| nothing after `stage D: loading XNU` | the segment copy or the XNULDRST search hung (each segment prints before its copy) |

## After either run

```bash
cat /sys/fs/pstore/console-ramoops-0
```

(the phone resets itself; if it does not, wait ~60 s for the watchdog, then hold power to reboot into LineageOS).
