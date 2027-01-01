"""Inspect and explicitly update fixed XZ Mods files, retaining verified backups."""
from __future__ import annotations
from contextlib import contextmanager
from datetime import datetime,timezone
import hashlib
from itertools import islice
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time
import uuid
import ctypes
from . import dj_profile,games,usb,usb_settings
from .cache import _safe_path,_regular,_publish_new
from .jobs import exclusive_lock

SETTINGS='VJ.Tools/XZ-Mods.cfg'
TRANSACTIONS='VJ.Tools/XZ-Mods-updates'
ALLOWED=('autoexec.bin',SETTINGS)

def digest(path):return usb.sha(_regular(path))

def revision(path,*,max_bytes=512*1024*1024):
    path=_safe_path(path)
    if not path.exists():return {'exists':False}
    path=_regular(path);before=path.stat()
    if before.st_size>max_bytes:raise ValueError('Selected XZ Mods file is unexpectedly large')
    value=digest(path);after=path.stat()
    if (before.st_dev,before.st_ino,before.st_size,before.st_mtime_ns)!=(after.st_dev,after.st_ino,after.st_size,after.st_mtime_ns):
        raise ValueError('File changed during inspection. Inspect the USB again.')
    return {'exists':True,'sha256':value,'bytes':after.st_size}

def identity(volume, *, media=False):
    volume=_safe_path(volume);info=usb.target_info(volume,boot_loader=not media);stat=volume.stat()
    return {'path':os.path.normcase(str(volume)),'device':str(stat.st_dev),'directory':str(stat.st_ino),
            'serial':str(info['volume_serial']) if info.get('volume_serial') is not None else None,'filesystem':info['filesystem'],'volume_root':info.get('volume_root')}

def check_target(volume,expected, *, media=False):
    if not isinstance(expected,dict) or identity(volume,media=media)!=expected:
        raise ValueError('The selected USB changed or was reconnected. Inspect it again before writing.')

def _check_revision(path,expected):
    if revision(path)!=expected:raise ValueError('The file changed since inspection. Reload the USB details before writing.')

def _mkdir(path):
    path=_safe_path(path);path.mkdir(parents=True,exist_ok=True);_safe_path(path)
    if not path.is_dir():raise ValueError('Expected an XZ Mods directory')

def _write(path,data):
    with _safe_path(path).open('xb') as stream:
        stream.write(data);stream.flush();os.fsync(stream.fileno())

def _receipt(folder,record):
    temp=folder/('.receipt-'+uuid.uuid4().hex)
    _write(temp,(json.dumps(record,indent=2)+'\n').encode())
    os.replace(temp,_safe_path(folder/'receipt.json'))

@contextmanager
def _lease(volume,expected):
    check_target(volume,expected)
    lock=_safe_path(Path(volume)/'.xzmods-write.lock')
    if lock.exists():
        _regular(lock)
        if lock.stat().st_nlink>1 or lock.stat().st_size>1 or lock.read_bytes() not in (b'',b'0'):raise ValueError('The XZ Mods write lock is not a recognized lock file')
    with exclusive_lock(lock,'Another XZ Mods window is writing to this USB'):
        check_target(volume,expected);yield

def _space(volume,bytes_needed):
    if shutil.disk_usage(volume).free<bytes_needed:raise ValueError(f'Not enough free space for a verified update and backup. Need about {bytes_needed//1048576+1} MiB.')

def _commit(volume,observed,target,expected,candidate,job):
    if target not in ALLOWED:raise ValueError('Unsupported XZ Mods destination')
    destination=_safe_path(Path(volume)/target)
    check_target(volume,observed);_check_revision(destination,expected);job.check()
    after=revision(candidate)
    if not after['exists']:raise ValueError('Verified replacement is missing')
    if expected==after:return {'unchanged':True,'revision':after,'backup':None}
    _space(volume,expected.get('bytes',0)+after['bytes']+1024*1024)
    parent=Path(volume)/TRANSACTIONS;_mkdir(parent)
    transaction=uuid.uuid4().hex;folder=parent/transaction;folder.mkdir()
    record={'format':'xz-mods-replacement/1','id':transaction,'target':target,'volume':observed,
            'before':expected,'after':after,'state':'preparing','created':datetime.now(timezone.utc).isoformat()}
    _receipt(folder,record)
    backup=None
    if expected['exists']:
        backup=folder/'previous.bin'
        with _regular(destination).open('rb') as src,backup.open('xb') as dst:
            shutil.copyfileobj(src,dst,1024*1024);dst.flush();os.fsync(dst.fileno())
        if revision(backup)!=expected:raise ValueError('The backup did not match the inspected file; original remains unchanged')
    record['state']='prepared';_receipt(folder,record)
    check_target(volume,observed);_check_revision(destination,expected);job.check()
    _mkdir(destination.parent)
    # Same-volume replace; cancellation ends at this boundary. Do not delete first.
    if expected['exists']:os.replace(_regular(candidate),destination)
    else:_publish_new(_regular(candidate),destination)
    try:
        check_target(volume,observed)
        if revision(destination)!=after:raise ValueError('Destination readback did not match')
        record['state']='committed';_receipt(folder,record)
    except Exception as exc:
        raise RuntimeError(f'Update may have been installed but readback failed. Reinspect the USB. Recovery files: {folder}. {exc}') from exc
    return {'unchanged':False,'revision':after,'backup':str(backup) if backup else None,'transaction_id':transaction}

def _record(volume,transaction):
    if not isinstance(transaction,str) or not re.fullmatch('[0-9a-f]{32}',transaction):raise ValueError('Invalid backup identifier')
    folder=_safe_path(Path(volume)/TRANSACTIONS/transaction)
    path=_regular(folder/'receipt.json')
    if path.stat().st_size>8192:raise ValueError('Invalid recovery receipt')
    record=json.loads(path.read_text())
    if not isinstance(record,dict) or record.get('format')!='xz-mods-replacement/1' or record.get('id')!=transaction or record.get('target') not in ALLOWED:
        raise ValueError('Unrecognized recovery receipt')
    if not isinstance(record.get('created'),str) or len(record['created'])>64:raise ValueError('Invalid backup date')
    for key in ('before','after'):
        rev=record.get(key)
        if not isinstance(rev,dict) or type(rev.get('exists')) is not bool:raise ValueError('Invalid backup revision')
        if rev['exists'] and (not re.fullmatch('[0-9a-f]{64}',str(rev.get('sha256'))) or type(rev.get('bytes')) is not int or not 0<=rev['bytes']<=512*1024*1024):
            raise ValueError('Invalid backup revision')
    return folder,record

def recoveries(volume):
    root=_safe_path(Path(volume)/TRANSACTIONS)
    if not root.exists():return []
    if not root.is_dir():raise ValueError('Recovery location is not a directory')
    results=[]
    for entry in islice(root.iterdir(),100):
        if not re.fullmatch('[0-9a-f]{32}',entry.name):continue
        try:
            folder,r=_record(volume,entry.name)
            if r['target']=='autoexec.bin' and r['before']['exists'] and revision(folder/'previous.bin')==r['before']:
                results.append({'id':entry.name,'created':r.get('created'),'state':r.get('state'),'previous':r['before'],'backup':str(folder/'previous.bin')})
        except (ValueError,OSError,KeyError):continue
    return sorted(results,key=lambda x:x.get('created') or '',reverse=True)[:20]

def read_settings(volume,resources):
    schema=usb_settings.contract(resources);path=_safe_path(Path(volume)/SETTINGS);rev=revision(path)
    try:
        if rev.get('bytes',0)>1023:raise ValueError('Settings file is larger than this runtime supports; original was preserved')
        values=usb_settings.parse(path.read_bytes(),schema) if rev['exists'] else usb_settings.defaults(schema)
    except ValueError as exc:return {'editable':False,'reason':str(exc),'revision':rev,'schema':schema}
    return {'editable':True,'values':values,'revision':rev,'schema':schema,'path':str(path)}

def inspect(volume,resources):
    volume=_safe_path(volume);observed=identity(volume)
    manifest=json.loads((Path(resources)/'runtime/manifest.json').read_text())
    loader=revision(volume/'autoexec.bin')
    from . import mod_versions,rekordbox_pdb,stem_library,stick_library
    try:space=shutil.disk_usage(volume);space={'free_bytes':space.free,'total_bytes':space.total}
    except OSError:space={'free_bytes':None,'total_bytes':None}
    try:recorded=mod_versions.lookup_loader(loader)
    except (OSError,ValueError):recorded=None
    return {'format':'xz-mods-usb/1','volume':str(volume),'identity':observed,'loader':loader,'recorded_mod_version':recorded,
            'installed_version':recorded.get('label') if recorded else None,'runtime_sha256':manifest['runtime_sha256'],'settings':read_settings(volume,mod_versions.settings_resources(volume,resources)),
            'backups':recoveries(volume),'games':games.installed(volume),'space':space,'stems':stem_library.stems_on_usb(volume),
            'rekordbox':stick_library.has_library(volume),'dj_profiles':dj_profile.summary(volume),**usb.target_info(volume)}

def _windows_volumes():
    """(root, label, drive type, filesystem, writable) for each lettered removable or fixed drive. filesystem and writable
    are None when Windows cannot read the volume."""
    kernel=ctypes.windll.kernel32;found=[]
    for number in range(26):
        root=Path(chr(65+number)+':/')
        if not kernel.GetLogicalDrives()&(1<<number):continue
        kind=kernel.GetDriveTypeW(str(root))
        if kind not in (2,3):continue
        label=ctypes.create_unicode_buffer(261);name=ctypes.create_unicode_buffer(64);flags=ctypes.c_uint32()
        try:known=kernel.GetVolumeInformationW(str(root),label,261,None,None,ctypes.byref(flags),name,64)
        except OSError:continue
        # FILE_READ_ONLY_VOLUME: a locked SD card or a write-protected stick.
        found.append((root,label.value,kind,name.value.upper() if known else None,not flags.value&0x80000 if known else None))
    return found

def discover(resources):
    """Drives the setup wizard can offer: USB volumes, plus any volume already carrying an XZ Mods loader.
    removable is True for a USB stick, disk or card (by its bus on Windows, so a stick Windows calls a fixed disk counts).
    filesystem is shown to the DJ; writable False means no loader can go on it. Each is None when unknown."""
    found=[]
    def describe(root,label,removable,filesystem=None,writable=None):
        loader=(root/'autoexec.bin').is_file();settings=(root/SETTINGS).is_file()
        rekordbox=root.joinpath('PIONEER','rekordbox','export.pdb').is_file() or root.joinpath('PIONEER','rekordbox','exportLibrary.db').is_file()
        if not (removable or loader):return
        found.append({'volume':str(root),'label':label or str(root),'removable':removable,'loader':loader,'settings':settings,'rekordbox':rekordbox,
                      'filesystem':filesystem or None,'writable':writable,'games':sum(game['installed'] for game in games.installed(root))})
    if os.name=='nt':
        for root,label,kind,filesystem,writable in _windows_volumes():
            describe(root,label,usb.on_usb(kind,usb.windows_bus(root),filesystem),filesystem,writable)
    elif sys.platform=='darwin':
        import subprocess
        from .host import mac_volume
        for root in Path('/Volumes').iterdir():
            if root.is_symlink() or not root.is_dir():continue
            try:
                # Network shares and plain folders also appear in /Volumes; keep only local /dev/disk mounts rooted at this entry.
                info=mac_volume(root)
                if Path(info['volume_root'])!=root:continue
                removable=os.stat(root).st_dev!=os.stat('/').st_dev
            except (OSError,ValueError,subprocess.SubprocessError):continue
            describe(root,root.name,removable,info.get('filesystem'),info.get('writable'))
    return {'format':'xz-usbs/1','usbs':found}

def _commit_loader(volume,observed,expected_loader,candidate,job,settings_change=None):
    changed=None
    if settings_change:
        _check_revision(volume/SETTINGS,settings_change['expected'])
        compatible=candidate.parent/'compatible-settings.cfg'
        _write(compatible,settings_change['data'])
        changed=_commit(volume,observed,SETTINGS,settings_change['expected'],compatible,job)
    try:
        result=_commit(volume,observed,'autoexec.bin',expected_loader,candidate,job)
    except BaseException as error:
        if changed:
            # Restore the profile only while the old loader and our exact adjusted
            # profile remain in place. Never overwrite an intervening user edit.
            try:
                check_target(volume,observed)
                if revision(volume/'autoexec.bin')==expected_loader and revision(volume/SETTINGS)==changed['revision']:
                    from .jobs import Job
                    rollback=candidate.parent/'rollback-settings.cfg'
                    _write(rollback,_regular(changed['backup']).read_bytes())
                    _commit(volume,observed,SETTINGS,changed['revision'],rollback,Job())
                else:
                    raise RuntimeError('Loader or settings changed during the failed switch')
            except (OSError,ValueError,RuntimeError) as recovery_error:
                raise RuntimeError(f'{error}. Settings recovery needs inspection: {recovery_error}. Original settings backup: {changed["backup"]}') from error
        raise
    if changed:result['settings_adjustment']={'backup':changed['backup'],'transaction_id':changed['transaction_id'],
        'removed_fields':settings_change['removed_fields'],'reset_fields':settings_change['reset_fields']}
    return result

def build_with_settings(volume,rbp,key,resources,job,settings_change,live_insert=None):
    from . import firmware
    live_insert_mode=firmware.normalize_live_insert(live_insert)
    volume=_safe_path(volume);observed=identity(volume);expected={'exists':False}
    with _lease(volume,observed):
        _check_revision(volume/'autoexec.bin',expected)
        with tempfile.TemporaryDirectory(prefix='.xzmods-version-',dir=volume) as temp:
            built=usb.build_usb(temp,rbp,key,resources,job,True,live_insert=live_insert_mode)
            result=_commit_loader(volume,observed,expected,Path(built['image']),job,settings_change)
        return {**built,**result,**usb.target_info(volume),'image':str(volume/'autoexec.bin')}

def update_loader(volume,expected_identity,expected_loader,rbp,key,resources,job,settings_change=None,live_insert=None):
    from . import firmware
    live_insert_mode=firmware.normalize_live_insert(live_insert)
    volume=_safe_path(volume)
    if not isinstance(expected_loader,dict) or expected_loader.get('exists') is not True:raise ValueError('Inspect an existing loader first')
    with _lease(volume,expected_identity):
        _check_revision(volume/'autoexec.bin',expected_loader)
        _space(volume,expected_loader['bytes']+_regular(rbp).stat().st_size*4+32*1024*1024)
        with tempfile.TemporaryDirectory(prefix='.xzmods-update-',dir=volume) as temp:
            candidate=usb.build_usb(temp,rbp,key,resources,job,True,live_insert=live_insert_mode)
            job.progress('backup','Backing up the existing loader before replacement')
            result=_commit_loader(volume,expected_identity,expected_loader,Path(candidate['image']),job,settings_change)
        return {'format':'xz-mods-loader-updated/1',**result,'live_insert':candidate.get('live_insert',live_insert_mode),'image':str(volume/'autoexec.bin'),'inspection':inspect(volume,resources)}

def save_settings(volume,expected_identity,expected_revision,values,resources,job):
    schema=usb_settings.contract(resources);data=usb_settings.serialize(values,schema);volume=_safe_path(volume)
    with _lease(volume,expected_identity):
        _check_revision(volume/SETTINGS,expected_revision)
        existing=read_settings(volume,resources)
        if not existing['editable']:raise ValueError(existing['reason'])
        if any(f.get('readonly') and values[f['key']]!=existing['values'][f['key']] for f in schema['fields']):raise ValueError('Reserved settings must be preserved')
        with tempfile.TemporaryDirectory(prefix='.xzmods-settings-',dir=volume) as temp:
            candidate=Path(temp)/'settings.cfg';_write(candidate,data)
            result=_commit(volume,expected_identity,SETTINGS,expected_revision,candidate,job)
        actual=read_settings(volume,resources)
        if not actual['editable'] or actual['values']!=values:raise RuntimeError('Saved preferences failed value readback; keep the backup')
        return {'format':'xz-mods-settings-saved/1',**result,'settings':actual,'identity':identity(volume)}

def restore_loader(volume,expected_identity,expected_loader,transaction,resources,job):
    volume=_safe_path(volume)
    with _lease(volume,expected_identity):
        folder,record=_record(volume,transaction)
        if record.get('volume')!=expected_identity:raise ValueError('This backup belongs to a different USB or folder')
        if record['target']!='autoexec.bin' or not record['before']['exists']:raise ValueError('This is not a loader backup')
        previous=_regular(folder/'previous.bin')
        if revision(previous)!=record['before']:raise ValueError('Backup checksum differs; nothing was restored')
        with tempfile.TemporaryDirectory(prefix='.xzmods-restore-',dir=volume) as temp:
            candidate=Path(temp)/'autoexec.bin';shutil.copyfile(previous,candidate)
            result=_commit(volume,expected_identity,'autoexec.bin',expected_loader,candidate,job)
        return {'format':'xz-mods-loader-restored/1',**result,'inspection':inspect(volume,resources)}


def support_candidates():
    """Metadata-only candidates. No loader hashing, music inspection, or writes."""
    found=[]
    if os.name=='nt':
        kernel=ctypes.windll.kernel32
        mask=kernel.GetLogicalDrives()
        for number in range(26):
            if not mask&(1<<number):continue
            path=Path(chr(65+number)+':/')
            kind=kernel.GetDriveTypeW(str(path))
            if kind not in (2,3):continue
            # support_sources validates fixed markers, parents and identities.
            found.append({'volume':str(path),'removable':kind==2})
    elif sys.platform=='darwin':
        from .host import mac_volume
        for path in Path('/Volumes').iterdir():
            if path.is_symlink() or not path.is_dir():continue
            try:
                if Path(mac_volume(path)['volume_root'])==path:found.append({'volume':str(path),'removable':True})
            except (OSError,ValueError):continue
    return found


def attach_loader_identity(result,prepared):
    """Commit the host's staged identity immediately after loader readback."""
    if prepared is not None:
        from . import controller_queue
        result['loader_identity']=controller_queue.finish_loader_request(prepared)
    return result


_UNINSTALL_FORMAT='xz-mods-uninstall-plan/1'
_STEM_INDEX='CDJMODS/index.json'
_GAME_EXTRAS={
    'doom':{'README.TXT'},
    'chex':{'chex.deh','chexdeh.txt'},
    'freedoom':{'COPYING.txt','CREDITS.txt','CREDITS-MUSIC.txt'},
}


_DIGEST_CACHE:dict[tuple,str]={}
_CACHE_AGE_NS=3_000_000_000  # Beyond FAT32 2 s mtime resolution.


def _stat_sig(st):
    return (st.st_dev,st.st_ino,st.st_size,st.st_mtime_ns,st.st_ctime_ns)


def _byte_revision(path,data,before):
    after=_regular(path).stat()
    if ((before.st_dev,before.st_ino,before.st_size,before.st_mtime_ns)!=(after.st_dev,after.st_ino,after.st_size,after.st_mtime_ns)
            or len(data)!=after.st_size):
        raise ValueError('File changed during inspection. Inspect the USB again.')
    return {'exists':True,'sha256':hashlib.sha256(data).hexdigest(),'bytes':after.st_size},_stat_sig(after)


def _removal_revision_with_stat(path,*,use_cache=True):
    # A maximum-size role has a page table in addition to its 512 MiB of PCM.
    from . import overcue_writer as oc
    limit=oc.MAX_PAGES*(oc.MAX_COMPRESSED+48)+24 if Path(path).name.endswith('.s16le.pgz') else 512*1024*1024
    path=_safe_path(path)
    if not path.exists():return {'exists':False},None
    reg=_regular(path)
    before=reg.stat()
    if before.st_size>limit:raise ValueError('Selected XZ Mods file is unexpectedly large')
    sig=_stat_sig(before)
    key=(str(reg),*sig)
    now_ns=time.time_ns()
    stable=(now_ns-before.st_mtime_ns>_CACHE_AGE_NS) and (now_ns-before.st_ctime_ns>_CACHE_AGE_NS)
    if use_cache and stable and key in _DIGEST_CACHE:
        return {'exists':True,'sha256':_DIGEST_CACHE[key],'bytes':before.st_size},sig
    value=digest(reg)
    after=reg.stat()
    if (before.st_dev,before.st_ino,before.st_size,before.st_mtime_ns)!=(after.st_dev,after.st_ino,after.st_size,after.st_mtime_ns):
        raise ValueError('File changed during inspection. Inspect the USB again.')
    after_sig=_stat_sig(after)
    if stable:
        if len(_DIGEST_CACHE)>=4096:_DIGEST_CACHE.pop(next(iter(_DIGEST_CACHE)))
        _DIGEST_CACHE[(str(reg),*after_sig)]=value
    return {'exists':True,'sha256':value,'bytes':after.st_size},after_sig


def _removal_revision(path):
    return _removal_revision_with_stat(path,use_cache=False)[0]


def _uninstall_core(volume,add,include_settings):
    """Recognise a loader by its exact local installation digest or a committed replacement."""
    from . import mod_versions
    loader,loader_sig=_removal_revision_with_stat(volume/'autoexec.bin')
    try:
        known=bool(mod_versions.lookup_loader(loader))
    except (OSError,ValueError,RuntimeError):
        known=False
    root=_safe_path(volume/TRANSACTIONS)
    if root.exists():
        if not root.is_dir():raise ValueError('Recovery location is not a directory')
        for folder in sorted(root.iterdir()):
            if not re.fullmatch('[0-9a-f]{32}',folder.name):continue
            try:
                folder,record=_record(volume,folder.name)
            except (ValueError,OSError,KeyError):
                continue
            if record.get('state')!='committed':continue
            settings=record['target']==SETTINGS
            if not settings and loader.get('exists') and record['after']==loader:known=True
            if settings and not include_settings:continue
            backup=folder/'previous.bin'
            previous,previous_sig=_removal_revision_with_stat(backup)
            if previous['exists'] and previous!=record['before']:continue
            category='settings' if settings else 'loader'
            if previous['exists']:add(backup,category,previous,previous_sig)
            receipt_path=_regular(folder/'receipt.json')
            receipt_st=receipt_path.stat()
            receipt_rev,receipt_sig=_byte_revision(receipt_path,receipt_path.read_bytes(),receipt_st)
            add(receipt_path,category,receipt_rev,receipt_sig)
    if known:add(volume/'autoexec.bin','loader',loader,loader_sig)
    if include_settings:
        cfg=_safe_path(volume/SETTINGS)
        if cfg.exists():
            reg_cfg=_regular(cfg)
            st_cfg=reg_cfg.stat()
            if st_cfg.st_size<=usb_settings.MAX_RECORD_BYTES:
                raw_cfg=reg_cfg.read_bytes()
                if raw_cfg.startswith(b'XZ_MODS_SETTINGS 1\n'):
                    cfg_rev,cfg_sig=_byte_revision(reg_cfg,raw_cfg,st_cfg)
                    add(reg_cfg,'settings',cfg_rev,cfg_sig)
    # Profile branding can include a DJ's only copy of a logo. It belongs to the DJ.
    return bool(loader.get('exists') and not known)


def _uninstall_games(volume,add):
    marker=_safe_path(volume/'VJTOOLS/games-enabled')
    if marker.exists():
        reg_marker=_regular(marker)
        st_marker=reg_marker.stat()
        if st_marker.st_size<=8:
            raw_marker=reg_marker.read_bytes()
            if raw_marker.strip() in (b'',b'1'):
                m_rev,m_sig=_byte_revision(reg_marker,raw_marker,st_marker)
                add(reg_marker,'games',m_rev,m_sig)
    for game,record in games.CATALOG.items():
        folder=_safe_path(volume/'VJTOOLS/Games'/record['directory'])
        card=_safe_path(folder/'game.json')
        if not card.exists():continue
        reg_card=_regular(card)
        st_card=reg_card.stat()
        if st_card.st_size>16384:continue
        raw_card=reg_card.read_bytes()
        try:
            info=json.loads(raw_card)
        except ValueError:
            continue
        if not isinstance(info,dict) or info.get('format')!='xz-game/1' or info.get('game')!=game:continue
        files=info.get('files')
        wad=record['wad']
        if not isinstance(files,dict) or info.get('wad')!=wad or files.get(wad)!=record['sha256']:continue
        # Never turn a filename provided by a USB manifest into a deletion target.
        for name in sorted({wad,'SOURCE.txt'}|_GAME_EXTRAS.get(game,set())):
            expected=files.get(name)
            if not isinstance(expected,str) or not re.fullmatch('[a-f0-9]{64}',expected):continue
            path=folder/name
            rev,sig=_removal_revision_with_stat(path)
            if rev.get('sha256')==expected:add(path,'games',rev,sig)
        c_rev,c_sig=_byte_revision(reg_card,raw_card,st_card)
        add(reg_card,'games',c_rev,c_sig)


def _owned_stem_files(folder):
    """Only the writer's canonical bundle and named sidecars can be removed."""
    from . import overcue_writer as oc
    if not oc.owned_by_xz_mods(folder.parent,folder.name):return []
    card=_safe_path(folder/'overcue-manifest.json')
    reg_card=_regular(card)
    st_card=reg_card.stat()
    raw_card=oc._read_bytes(reg_card,'manifest')
    doc=oc._parse_json(raw_card,'manifest')
    runtime=doc.get('runtime')
    roles=doc.get('roles')
    if not isinstance(runtime,dict) or not isinstance(roles,dict):return []
    frames=runtime.get('frames')
    rate=runtime.get('sample_rate',oc.UNLABELLED_RATE)
    if type(frames) is not int or not 0<frames<=oc.MAX_FRAMES or type(rate) is not int or rate not in oc.PROFILES:return []
    profile=oc.PROFILES[rate]
    if doc.get('schema')!=profile['manifest_schema']:return []
    allowed_magics=(profile['magic'],b'OVPGZ001') if rate==oc.UNLABELLED_RATE else (profile['magic'],)
    pcm={}
    tables={}
    files=[]
    seen_magic=None
    for role in oc.ROLES:
        meta=roles.get(role)
        name=oc.role_file(role)
        if not isinstance(meta,dict) or meta.get('file')!=name or meta.get('bytes')!=frames*4:return []
        digest_hex=meta.get('sha256')
        table_digest=meta.get('page_table_sha256')
        if (not isinstance(digest_hex,str) or not re.fullmatch('[0-9a-f]{64}',digest_hex)
                or not isinstance(table_digest,str) or not re.fullmatch('[0-9a-f]{64}',table_digest)):
            return []
        pcm[role]=digest_hex
        tables[role]=table_digest
        path=_safe_path(folder/name)
        if not path.exists():continue  # Allow a retry after a partially completed removal.
        with _regular(path).open('rb') as stream:
            pages=-(-(frames*4)//oc.PAGE_BYTES)
            table=stream.read(24+pages*48)
        magic=table[:8]
        if (magic not in allowed_magics or (seen_magic is not None and magic!=seen_magic)
                or len(table)!=24+pages*48 or hashlib.sha256(table).hexdigest()!=table_digest):
            return []
        seen_magic=magic
        files.append((path,None,None))
    valid_names={oc.flac_bundle_name(profile['page_codec'],pcm,tables)}
    if rate==oc.UNLABELLED_RATE:valid_names.add(oc.bundle_name(pcm))
    if seen_magic==b'OVPGZ001':valid_names={oc.bundle_name(pcm)}
    elif seen_magic is not None:valid_names={oc.flac_bundle_name(profile['page_codec'],pcm,tables)}
    if folder.name not in valid_names:return []
    for name in oc.WAVEFORM_FILES:
        path=_safe_path(folder/name)
        if not path.exists():continue
        try:
            oc.check_waveform(path,frames,rate)
        except ValueError:
            continue
        files.append((path,None,None))
    card_rev,card_sig=_byte_revision(reg_card,raw_card,st_card)
    return [*files,(reg_card,card_rev,card_sig)]


def _stem_index_change(volume,bundles):
    """Keep foreign entries and metadata in both library namespaces. Refuse a divergent second index."""
    from . import overcue_writer as oc, overcue_index_v2 as v2
    mods=volume/'CDJMODS'
    index,raw=oc.read_index(mods)
    v2_dir=_safe_path(mods/'index-v2')
    if _safe_path(mods/'index-v2-pending').exists():
        raise ValueError('The USB stem index has an unfinished update. Repair the index before removing stems.')
    if v2_dir.exists():
        current=v2.prepare(index)
        expected={(ns,track):data for (ns,_),rows in current[1].items() for track,data in rows}
        if v2.read(v2_dir)!=expected:raise ValueError('The two stem indexes differ. Repair the index before removing stems.')
    if raw is None:return None,None
    if index.get('keyed_by') not in (None,'export.pdb','exportLibrary.db'):
        raise ValueError('The USB stem index uses an unknown library key. XZ Mods left it unchanged.')
    tables=('tracks','tracks_onelibrary')
    count=0
    for table in tables:
        entries=index.get(table,{})
        for key,row in list(entries.items()):
            if isinstance(row.get('bundle'),str) and row['bundle'] in bundles:
                del entries[key]
                count+=1
    if not count:return None,None
    new=json.dumps(index,ensure_ascii=True,separators=(',',':'),allow_nan=False).encode()+b'\n'
    if len(new)>oc.MAX_INDEX_JSON:raise ValueError('The updated stem index is too large.')
    if v2_dir.exists():v2.prepare(index)
    change={'path':_STEM_INDEX,'entries':count,'v2':v2_dir.exists(),'before':hashlib.sha256(raw).hexdigest(),
            'after':hashlib.sha256(new).hexdigest()}
    if (not v2_dir.exists() and not any(index.get(k) for k in tables)
            and set(index)<={'keyed_by','schema',*tables} and index.get('keyed_by') in (None,'export.pdb','exportLibrary.db')):
        return change,None
    return change,new


def _uninstall_stems(volume,add,job):
    from . import overcue_writer as oc
    root=_safe_path(volume/'CDJMODS/stems')
    if not root.exists():return None
    bundles=set()
    for folder in sorted(root.iterdir()):
        if job:job.check()
        _safe_path(folder)
        if not folder.is_dir() or not oc.BUNDLE.fullmatch(folder.name):continue
        files=_owned_stem_files(folder)
        if files:
            bundles.add(folder.name)
            for item in files:
                if isinstance(item,tuple):add(item[0],'stems',item[1],item[2])
                else:add(item,'stems')
    if not bundles:return None
    change,new=_stem_index_change(volume,bundles)
    if change and new is None:
        add(volume/_STEM_INDEX,'stems')
        return None
    return change


def _rewrite_stem_index(volume,plan):
    from . import overcue_index_v2 as v2
    bundles={Path(f['path']).parent.name for f in plan['files'] if f['category']=='stems'}
    change,data=_stem_index_change(volume,bundles)
    if change!=plan['index_update'] or data is None:raise ValueError('USB stem index changed. Preview removal again.')
    path=_safe_path(volume/_STEM_INDEX)
    pending=path.parent/('.xzmods-index-'+uuid.uuid4().hex)
    previous=_regular(path).read_bytes()
    if hashlib.sha256(previous).hexdigest()!=change['before']:raise ValueError('USB stem index changed.')
    try:
        _write(pending,data)
        if digest(pending)!=change['after'] or digest(path)!=change['before']:raise ValueError('USB stem index changed.')
        check_target(volume,plan['identity'])
        if change['v2']:v2.mark_pending(path.parent)
        try:
            os.replace(pending,path)
            if digest(path)!=change['after']:raise ValueError('Failed to verify the updated stem index.')
            if change['v2']:v2.publish(path.parent,v2.prepare(json.loads(data)),prune=False)
        except (OSError,ValueError):
            # Keep every stem file until both indexes agree. If the second publication
            # failed, restore the JSON matching the still-active generation for a retry.
            if change['v2']:
                check_target(volume,plan['identity'])
                active=v2.read(path.parent/'index-v2')
                for payload,key in ((previous,'before'),(data,'after')):
                    groups=v2.prepare(json.loads(payload))[1]
                    if active!={(ns,k):v for (ns,_),rows in groups.items() for k,v in rows}:continue
                    actual=digest(path)
                    if actual!=change[key] and actual in (change['before'],change['after']):
                        _write(pending,payload)
                        os.replace(pending,path)
                    flag=_safe_path(path.parent/'index-v2-pending')
                    if flag.exists() and digest(path)==change[key] and _regular(flag).read_bytes()==v2.PENDING_CONTENT:
                        flag.unlink()
                    break
            raise
    finally:
        if pending.exists():_regular(pending).unlink()


def _plan_uninstall_usb(volume,*,include_settings=False,include_games=False,include_stems=False,job=None):
    if any(type(flag) is not bool for flag in (include_settings,include_games,include_stems)):
        raise ValueError('Uninstall options must be booleans')
    volume=_safe_path(volume)
    observed=identity(volume)
    files=[]
    dirs=set()
    stats={}
    def add(path,category,rev=None,sig=None):
        if job:
            job.check()
            if len(files)%16==0:job.progress('verify',f'Checking XZ Mods files ({len(files)})')
        path=_regular(path)
        rel=path.relative_to(volume)
        st=path.stat()
        if st.st_nlink>1:raise ValueError('Linked files cannot be removed: '+str(rel))
        if rev is None:
            rev,sig=_removal_revision_with_stat(path)
        elif sig is None:
            sig=_stat_sig(st)
        if not rev['exists']:raise ValueError('A USB file changed. Preview removal again.')
        rel_posix=rel.as_posix()
        files.append({'path':rel_posix,'bytes':rev['bytes'],'sha256':rev['sha256'],'category':category})
        stats[rel_posix]=sig
        dirs.update(p.as_posix() for p in rel.parents if p.parts)
    unknown=_uninstall_core(volume,add,include_settings)
    if include_games:_uninstall_games(volume,add)
    change=_uninstall_stems(volume,add,job) if include_stems else None
    check_target(volume,observed)
    files.sort(key=lambda item:item['path'])
    canonical={'schema':_UNINSTALL_FORMAT,'include_settings':include_settings,'include_games':include_games,
               'include_stems':include_stems,'files':files,'dirs':sorted(dirs,key=lambda s:(-len(Path(s).parts),s)),
               'index_update':change,'loader_preserved':unknown,'identity':observed}
    plan_sha256=hashlib.sha256(json.dumps(canonical,sort_keys=True,separators=(',',':')).encode()).hexdigest()
    plan={**canonical,'format':_UNINSTALL_FORMAT,'volume':str(volume),
          'total_bytes':sum(item['bytes'] for item in files),'plan_sha256':plan_sha256,'music_preserved':True}
    return plan,stats


def preview_uninstall_usb(volume,*,include_settings=False,include_games=False,include_stems=False,job=None):
    """Plan only known XZ Mods files. Discovery never trusts USB-provided paths."""
    return _plan_uninstall_usb(
        volume,include_settings=include_settings,include_games=include_games,include_stems=include_stems,job=job
    )[0]


@contextmanager
def _uninstall_lease(volume,expected_identity,include_stems):
    with _lease(volume,expected_identity):
        if not include_stems or not _safe_path(volume/'CDJMODS/stems').is_dir():
            yield
            return
        # The stem writer has its own lease. Never unlink its persistent lock file.
        lock=_safe_path(volume/'CDJMODS/.xz-mods.lock')
        if lock.exists() and (_regular(lock).stat().st_nlink>1 or lock.stat().st_size>1 or lock.read_bytes() not in (b'',b'0')):
            raise ValueError('The stem write lock is not a recognized lock file')
        with exclusive_lock(lock,'Another XZ Mods window is writing stems to this USB'):
            check_target(volume,expected_identity)
            yield


def uninstall_usb(volume,expected_identity,expected_plan,job,*,include_settings=False,include_games=False,include_stems=False):
    """Rebuild the complete plan inside the write lease. Never delete a path supplied by the caller."""
    volume=_safe_path(volume)
    if not isinstance(expected_plan,dict) or expected_plan.get('format')!=_UNINSTALL_FORMAT:
        raise ValueError('Preview the XZ Mods files to remove first.')
    flags=dict(include_settings=include_settings,include_games=include_games,include_stems=include_stems)
    if any(expected_plan.get(k) is not v for k,v in flags.items()):
        raise ValueError('Uninstall options changed since preview. Reload the removal plan.')
    with _uninstall_lease(volume,expected_identity,include_stems):
        current,observed_stats=_plan_uninstall_usb(volume,**flags,job=job)
        if (current['plan_sha256']!=expected_plan.get('plan_sha256')
                or 'files' in expected_plan and current['files']!=expected_plan['files']):
            raise ValueError('USB files changed since preview. Preview removal again before deleting.')
        job.check()
        if current['index_update']:_rewrite_stem_index(volume,current)
        removed=[]
        freed=0
        # Remove index entries before their files. Keep manifests and receipts until their
        # payloads are gone so a second preview can finish an interrupted removal.
        def order(item):
            rel=item['path']
            return (0 if rel==_STEM_INDEX else 1 if rel=='autoexec.bin' else
                    3 if rel.endswith(('/overcue-manifest.json','/receipt.json','/game.json')) else 2,rel)
        for idx,item in enumerate(sorted(current['files'],key=order)):
            job.check()
            job.progress('uninstall',f"Removing XZ Mods files ({idx+1}/{len(current['files'])})")
            check_target(volume,expected_identity)
            rel=item['path']
            target=_safe_path(volume/rel)
            if not target.exists():raise ValueError('USB file changed. Preview removal again.')
            reg=_regular(target)
            st=reg.stat()
            if st.st_nlink>1 or st.st_size!=item['bytes'] or _stat_sig(st)!=observed_stats.get(rel):
                raise ValueError('USB file changed. Preview removal again.')
            _DIGEST_CACHE.pop((str(reg),*observed_stats[rel]),None)
            reg.unlink()
            removed.append(rel)
            freed+=item['bytes']
        for rel_dir in current['dirs']:
            check_target(volume,expected_identity)
            try:_safe_path(volume/rel_dir).rmdir()
            except OSError:pass  # A directory containing even one unlisted file stays.
        return {'format':'xz-mods-usb-uninstalled/1','volume':str(volume),'identity':identity(volume),
                'removed_files':removed,'removed_count':len(removed),'freed_bytes':freed,'music_preserved':True}

