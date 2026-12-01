"""原Flash/置备材料输出目录权限；仅作用于调用方新建、受忽略的目录。"""
import os
from pathlib import Path
import re
import subprocess

def restrict_directory(directory):
    directory=Path(directory).resolve(strict=True)
    if not directory.is_dir() or directory.is_symlink(): raise ValueError('私有输出目标不是普通目录')
    if os.name=='nt':
        result=subprocess.run(['whoami','/user','/fo','csv','/nh'],capture_output=True,check=True)
        match=re.search(rb'S-1-[0-9-]+',result.stdout)
        if not match: raise ValueError('无法确定当前Windows用户')
        sid=match[0].decode('ascii')
        subprocess.run(['icacls',str(directory),'/inheritance:r','/grant:r',f'*{sid}:(OI)(CI)F'],capture_output=True,check=True)
    else: directory.chmod(0o700)
