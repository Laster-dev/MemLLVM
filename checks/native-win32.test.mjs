import assert from 'node:assert/strict';
import { test } from 'node:test';
import { read } from './workspace.mjs';

for (const template of ['MemLLVMConsoleApp', 'MemLLVMWin32App']) {
  test(template + ' keeps Win32 applications independent of the x64 SDK', () => {
    const xml = read('vs/templates/' + template + '/Project.vcxproj').replace(/<!--[\s\S]*?-->/g, '');
    const configurations = [...xml.matchAll(/<ProjectConfiguration\b[^>]*Include="([^"]+)"[^>]*>([\s\S]*?)<\/ProjectConfiguration>/g)];
    const groups = [...xml.matchAll(/<PropertyGroup\b([^>]*)>([\s\S]*?)<\/PropertyGroup>/g)];
    for (const mode of ['Debug', 'Release']) {
      for (const platform of ['Win32', 'x64']) {
        const key = mode + '|' + platform;
        const entry = configurations.find(([, name]) => name === key);
        assert.ok(entry, 'Missing project configuration ' + key);
        assert.ok(entry[2].includes('<Configuration>' + mode + '</Configuration>'));
        assert.ok(entry[2].includes('<Platform>' + platform + '</Platform>'));
        const group = groups.find(([, attributes]) => attributes.replace(/\s/g, '').includes("'$(Configuration)|$(Platform)'=='" + key + "'"));
        assert.ok(group, 'Missing property group for ' + key);
        assert.match(group[2], /<ConfigurationType>\s*Application\s*<\/ConfigurationType>/);
        if (platform === 'Win32') {
          // Omitting PlatformToolset can silently select the legacy v100 toolset.
          assert.ok(group[2].includes('<PlatformToolset>$(DefaultPlatformToolset)</PlatformToolset>'), key);
        }
      }
    }

    const sdk = [];
    for (const [tag, path] of xml.matchAll(/<Import\b[^>]*Project="([^"]+)"[^>]*>/g)) {
      const file = path.split(/[\\/]/).pop();
      if (/^MemLLVM\.(props|targets)$/i.test(file)) {
        sdk.push(file);
        assert.match(tag.replace(/\s/g, ''), /Condition="'\$\(Platform\)'=='x64'(?:andExists\('[^']+'\))?"/i);
      } else {
        assert.match(path, /^\$\((?:VCTargetsPath|UserRootDir)\)[\\/]Microsoft\.Cpp\./i);
      }
    }
    assert.deepEqual(sdk.sort(), ['MemLLVM.props', 'MemLLVM.targets']);
    const customStep = xml.match(/<(?:Target|UsingTask|Exec|CustomBuild(?:Step)?|PreBuildEvent|PreLinkEvent|PostBuildEvent|CLToolExe|LinkToolExe)\b/i);
    assert.equal(customStep?.[0], undefined, 'Unexpected custom build step in template');
  });
}
