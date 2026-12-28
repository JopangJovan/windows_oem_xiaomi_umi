#!/bin/bash
# Signs and catalogues qcom-pil (firmware loader) and qcom-smmu/main (main SMMU, video clients). Run inside umi-woa-dev. Driver code is unmodified apart from patch_qcsmmu.py.
set -e; C="-certs /ws/tools/cert/umi-cs.crt -key /ws/tools/cert/umi-cs.key -h sha256"
pack() { rm -rf /tmp/pk; mkdir -p /tmp/pk; cp $1/*.sys $1/*.inf /tmp/pk/; cp $1/*.bin /tmp/pk/ 2>/dev/null || true; cd /tmp/pk
  for f in *.sys; do osslsigncode remove-signature -in $f -out /tmp/ns.sys >/dev/null 2>&1 && mv /tmp/ns.sys $f; rm -f /tmp/ns.sys; osslsigncode sign $C -in $f -out /tmp/sg.sys | tail -1; mv /tmp/sg.sys $f; done
  /ws/tools/generate-cat-file/gencat.sh -o /tmp/p.cat -h "$3" -O _v100_ARM64 -A 2:10.0 *; osslsigncode sign $C -in /tmp/p.cat -out /tmp/pk/$2.cat | tail -1; rm -f /tmp/p.cat
  mkdir -p $1/out; cp -f /tmp/pk/* $1/out/; ls -l $1/out; }
pack /ws/gpu-port/qcom-pil qcpil_umi 'ACPI\QCOM251B'
pack /ws/gpu-port/qcom-smmu/main qcsmmu0_umi 'ACPI\QCOM2509'
