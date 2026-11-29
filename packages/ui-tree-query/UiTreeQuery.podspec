require 'json'

unless defined?(install_modules_dependencies)
  # Defined by react_native_pods.rb when the Podfile loads; required manually for `pod ipc spec`.
  rn = File.dirname(`node --print "require.resolve('react-native/package.json')"`)
  require File.join(rn, 'scripts/react_native_pods')
end

package = JSON.parse(File.read(File.join(__dir__, 'package.json')))

Pod::Spec.new do |s|
  s.name           = 'UiTreeQuery'
  s.version        = package['version']
  s.summary        = package['description']
  s.description    = package['description']
  s.license        = package['license']
  s.author         = package['author']
  s.homepage       = package['homepage']
  s.platforms      = {
    :ios => '16.4'
  }
  s.swift_version  = '5.9'
  s.source         = { git: 'https://github.com/0xlek/ui-tree-query' }
  s.static_framework = true

  s.dependency 'ExpoModulesCore'

  # Swift/Objective-C compatibility
  s.pod_target_xcconfig = {
    'DEFINES_MODULE' => 'YES',
    'CLANG_CXX_LANGUAGE_STANDARD' => 'c++20',
    # The module only ships in Debug builds, where Xcode compiles at -O0: the C++ core (tree join,
    # coverage, trace analysis) is about ten times faster optimised, and it runs while the app does.
    'GCC_OPTIMIZATION_LEVEL' => '2',
  }
  # React-jsi and its header paths for the trace recorder's JSI binding (prebuilt React included).
  # Called after pod_target_xcconfig is set, because it merges into it.
  install_modules_dependencies(s)

  s.source_files = "ios/**/*.swift", "cpp/**/*.{h,hpp,cpp}"
  s.public_header_files = "cpp/UiTreeQueryCore.h"
  s.resource_bundles = { 'UiTreeQuery' => ['js/ui-tree-query-walker.js', 'js/ui-tree-query-actions.js'] }

  s.test_spec 'Tests' do |test_spec|
    test_spec.source_files = 'test/ios/**/*.swift'
    # The bundle links the module's C++ core and React's C++ codegen; neither pulls in libc++ on its own.
    test_spec.libraries = 'c++'
  end
end
