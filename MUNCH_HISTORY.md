# Source history and acknowledgements

The original local clone was shallow. The root in this export reproduces the
[Android Common Kernel revision](https://android.googlesource.com/kernel/common/+/5263ab2432735280df98d8e3577fd56879abf966)
as a snapshot. For earlier history, authorship and review records, follow
the linked upstream commit. The original tree object is
`bd3a6fd70fe179bcf5195ec0126fecda0ae7e910`.

The next 18 local commits retain their author records and messages with an
Original-Commit trailer. Reparenting changed commit IDs. Each exported tree
was compared with its original Git tree. The camera bring-up was present as
working tree changes and is recorded separately after the mapped commits.

## Credits

* Linux kernel contributors, maintainers of the stable series, the Android
  Common Kernel team, Qualcomm and the Linux MSM community for the base and
  platform support. See [CREDITS](CREDITS), [MAINTAINERS](MAINTAINERS) and
  file headers for individual contributions.
* Xiaomi and contributors to [Danda420/kernel_xiaomi_sm8250](https://github.com/Danda420/kernel_xiaomi_sm8250)
  for downstream board and driver references.
* Munch DTS reference credited to Luka Panio. Alioth and Samsung AMS667XX01
  references credited to Vitalii Skorkin (Nikroks). The FT8756 reference
  credits FocalTech Systems, Xiaomi and Nikroks. These are development
  references, distinct from the specific L11R and FT3658U implementations.
* Griffin Kroah-Hartman and AWINIC Technology for the
  [AW86927 source](https://github.com/torvalds/linux/blob/4dd10fbbeb9c33709edc89916e19c03c780a0751/drivers/input/misc/aw86927.c)
  and upstream device-tree binding contributors for haptics support.
* Yong Zhang for the [clock orphan adoption change](https://lkml.iu.edu/2612.1/15391.html).

The kernel's [COPYING](COPYING), [LICENSES](LICENSES/) and file-level
SPDX notices apply. This export does not grant rights to external firmware,
ROM images or trademarks. Please report missing attribution with a source
link, revision and affected path.

## Original and exported revisions

| Original commit | Exported commit |
| --- | --- |
| `5263ab2432735280df98d8e3577fd56879abf966` | `075c9e8bd10da3f63cfbe37345dfdfe1d709510f` |
| `9cc9dfb636cef986763aa21d87e0f2a9af78e58c` | `57718195e8a5ccdf9bccf583a2b119a7f341af66` |
| `16f718dd09f3c6d4e2aac97dc6fff25b4f4d11cd` | `ba3c1891e4c65da97c60432c50f4b9ccea52c54c` |
| `f76c27cc7c093bd5efa9280f1e13465fbc8f61d6` | `82a1753dc00005f4964a84bec54c0de87460b5de` |
| `1d40ef64e3ba27b0bf98a60740e03f607de32b22` | `122b032076d7539f815de756c7b9015782d3ee9f` |
| `14212984de8d7ebd373031b3726ef40f369def2e` | `d30fae4aa51cf930e81d395794841052e9ccbc1f` |
| `a8fd9fc71f2ec2385de1075ce9f17db9b8c1f498` | `d041a54f71ae274c1797e930fcf17f8c8ab39f47` |
| `1dda5d37d440031b8194457cfef50b64bd8f14b3` | `8fee839da6d82782be1e5514cdfc4df702d14a2a` |
| `d5175bba497ee7fbb0f539579b645dfc5ab3e97b` | `943cf5d3d36c2b231b02f14d916c4a3cd4c9b5e1` |
| `5c3fa400cccc42d88bedd0a8fddc4ff1dcf40cb4` | `427fb27f4c3cccbe69797bb005ffd6c558db7337` |
| `1ef9e2c28789858c2f9ad38b72ed1373c79e9763` | `c872414904ca104084f7204e9b538ed474895d9c` |
| `8cac93ae3c56229d735a00fed4946e1a08f6304f` | `c4c8f03412afca571d0b403e54c951143d3d547f` |
| `d3930eddee949bff2d4da5dd0578299187711ecd` | `ee14a0f41dd0c426a27caf81b5f0673ffe974160` |
| `afed34f237ff5d08b7f43d5ef68564152cd6cd22` | `89584403dce5befa35853d9a0bb8674a9d5837ab` |
| `91d5d133e33752871e37917b051e99ab315afcd1` | `c7681778ed21d41cf1c1a084c572df53db7c2edb` |
| `5f68243c176d4c470a41b302a73b71dd98a388a4` | `2da8fdb52d63f28afdd83a1e5d22eb25ac832d73` |
| `789e06dcc53d4d508a0882e745d6c57c6184479e` | `35f516c6d949fab8228b7e1c590e2f485edb92ef` |
| `96e7fe5e8418dda131082e262aaa5b014fc2c548` | `74eb5d8ab181e27eb43b902e15fb38cf30f85011` |
| `39f07f2cf364bb2841955292e458ebc7cdd6a4c4` | `bb99a884477b25978be3f0959d33b1ce3e76f89b` |
